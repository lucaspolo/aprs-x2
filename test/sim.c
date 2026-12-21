/* The BK4819's FSK modem as registers over a tone level cut from noisy AFSK audio: free-running bit clock at REG_72,
 * sync search on REG_5A, REG_5D windows, an 8-word FIFO. The firmware's fskrx.c and the app's aprs_rx.c run on top.
 *
 *   sim [PACKETS] [STALL] [ORDER]    STALL: every so many ticks of 10 ms, 80 ms without a tick (a screen redraw); 0: none
 *                                    ORDER: the order of the bits in a FIFO word, 0 to 3 as in aprs_rx.c */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver/bk4819.h"
#include "radio/fskrx.h"
#include "radio/ax25.h"
#include "radio/afsk.h"
#include "aprs_rx.h"

#define FS 48000
static uint16_t reg[256];
static uint32_t now_ms = 100000;
static uint8_t scratch[0x4000];
uint32_t SYSTEM_Ms(void) { return now_ms; }
uint8_t *SCRATCH_Get(uint32_t *n) { *n = sizeof scratch; memset(scratch, 0xA5, sizeof scratch); return scratch; }
static bool carrier;
void MON_Event(const char *a, const char *b) { (void)a; (void)b; }
void MON_Line(const char *a) { (void)a; }
char *APPS_PutInt(char *b, int v) { return b + sprintf(b, "%d", v); }
uint16_t RADIO_Rssi(void) { return 100; }
bool RADIO_Carrier(void) { return carrier; }

static uint16_t fifo[8], sh, irq, last_word; static unsigned fn, nbit, left; static bool on, synced, over; static double t_next; static unsigned lost;
void BK4819_WriteRegister(uint8_t r, uint16_t v)
{
	if (r == 0x02) return;
	reg[r] = v;
	if (r == 0x59) {
		if (v & 0x4000) { fn = 0; on = synced = false; over = false; }
		if (v & 0x1000) { on = true; synced = false; sh = 0; nbit = 0; t_next = -1; }
	}
}
uint16_t BK4819_ReadRegister(uint8_t r)
{
	uint16_t v;
	if (r == 0x0C) return irq ? 1 : 0;
	if (r == 0x02) { v = irq; irq = 0; return v; }
	if (r == 0x5F) { if (!fn) return last_word; v = last_word = fifo[0]; memmove(fifo, fifo + 1, 14); fn--; return v; }
	return reg[r];
}
#include "bk4819_fsk.h"

static unsigned order;
static uint16_t fifo_word(void)
{
	uint16_t v = 0;
	for (unsigned k = 0; k < 16; k++)          /* k-th on the air */
		v |= (uint16_t)((sh >> (15 - k) & 1u) << (k ^ (order & 1 ? 0 : 7) ^ (order & 2 ? 8 : 0)));
	return v;
}
static void chip_bit(int b)
{
	sh = (uint16_t)(sh << 1 | b); nbit++;
	if (!synced) {
		if (nbit >= 16 && (sh == reg[0x5A] || sh == (uint16_t)~reg[0x5A])) {
			synced = true; nbit = 0; irq |= BK4819_INT_FSK_SYNC;
			left = (reg[0x5D] >> 8) + 1u + ((reg[0x5D] >> 5 & 7u) << 8);
		}
		return;
	}
	if (nbit == 16) {
		nbit = 0;
		if (fn < 8) fifo[fn++] = fifo_word(); else lost++;
		if (fn == (reg[0x5E] & 7u)) irq |= BK4819_INT_FSK_FULL;
		left = left > 2 ? left - 2 : 0;
		if (!left) { on = false; irq |= BK4819_INT_FSK_RX_DONE; }
	}
}

static double gauss(void)
{
	double u = (rand() + 1.0) / (RAND_MAX + 2.0), v = rand() / (double)RAND_MAX;
	return sqrt(-2 * log(u)) * cos(6.283185307 * v);
}
static Afsk_t det; static double phase, ppm; static unsigned long tick_n;
static unsigned stall_every, stall;
static void audio(double hz, double amp, double noise)
{
	phase += 6.283185307 * hz / FS;
	double x = amp * sin(phase) + noise * gauss();
	if (x > 32000) x = 32000; if (x < -32000) x = -32000;
	AFSK_Sample(&det, (int16_t)x);
	tick_n++;
	if (on) {
		double step = FS / (reg[0x72] / 10.32444) * (1 + ppm * 1e-6);
		if (t_next < 0) t_next = tick_n + step * (rand() / (double)RAND_MAX);
		if (tick_n >= t_next) { t_next += step; chip_bit(det.level); }
	}
	if (tick_n % (FS / 1000) == 0) now_ms++;
	if (tick_n % (FS / 100) == 0) {
		if (stall) stall--; else RX_Tick();
		if (stall_every && !RX_Busy() && tick_n / (FS / 100) % stall_every == 0) stall = 8;
	}
}

static unsigned good, wrong; static uint8_t want[300]; static unsigned want_n;
static void got(const uint8_t *f, unsigned n)
{
	if (n == want_n - 2u && !memcmp(f, want, n)) good++;
	else { char t[300]; wrong++; if (FSKRX_Stat()->mode || reg[0x72] == 0x3065) return; if (AX25_ToText(f, n, t, sizeof t)) printf("   WRONG %s\n", t); }
}

int main(int argc, char **argv)
{
	static const char *const NAME[] = { "2200 X2", "2400 X2", "2200", "2400" };
	double amp = 6000; int packets = argc > 1 ? atoi(argv[1]) : 60; int fails = 0;
	stall_every = argc > 2 ? (unsigned)atoi(argv[2]) : 0;
	order = argc > 3 ? (unsigned)atoi(argv[3]) : 0;
	for (int prof = 0; prof < 3; prof++) {
		static const double SNR[] = { 99, 14, 10, 8, 6, 4 };
		for (unsigned q = 0; q < sizeof SNR / sizeof SNR[0]; q++) {
			double noise = amp / sqrt(2) / pow(10, SNR[q] / 20) * sqrt(FS / 2 / 3000.0);   /* SNR in 3 kHz */
			srand(7); AFSK_Init(&det, FS); good = wrong = lost = 0; memset(reg, 0, sizeof reg); irq = 0; on = false; fn = 0;
			reg[0x3F] = 0; ppm = 30;
			RX_Stop(); RX_Open(got); RX_Start(RX_2400); RX_Start((uint8_t)prof);
			for (int p = 0; p < packets; p++) {
				char info[120]; Ax25Tx_t t; int lv; double s = 0;
				snprintf(info, sizeof info, "!2332.%02dS/04638.%02dW>N0CALL teste %d ~~~~ 73 de Sao Paulo %d", p, rand() % 100, p, rand());
				want_n = AX25_BuildUi(want, sizeof want, "APZUV5", "N0CALL-9", p & 1 ? "WIDE1-1,WIDE2-1" : "N0CALL-3,WIDE2", (uint8_t *)info, (unsigned)strlen(info));
				carrier = false;
				for (int i = 0, n = FS / 1000 * (400 + rand() % 3500); i < n; i++) audio(0, 0, amp);
				carrier = true;
				AX25_TxStart(&t, want, want_n, 40, 5);
				while ((lv = AX25_TxNext(&t)) >= 0)
					for (s += FS / 1200.0; s >= 1; s--) audio(lv ? 1200 : 2200, amp, noise);
				carrier = false;
				for (int i = 0; i < FS / 3; i++) audio(0, 0, amp);
			}
			printf("%-8s SNR %3.0f dB: %3u of %d  wrong %u  shown %u/%u  fifo lost %u\n", NAME[prof], SNR[q], good, packets, wrong, RX_Good(), RX_Seen(), lost);
			if (prof == 0 && SNR[q] > 90 && good < (unsigned)packets * 9 / 10) fails++;
			/* Below 10 dB a mended packet can, rarely, be a corrupted one that still looks like APRS (README, "Limitações"). */
			if (wrong && prof <= RX_2400_X2 && SNR[q] >= 10) fails++;
		}
	}
	{	/* noise alone, half an hour, with the X2 profile */
		srand(3); AFSK_Init(&det, FS); good = wrong = 0; want_n = 2; carrier = false;
		RX_Stop(); RX_Start(RX_2400); RX_Start(RX_2200_X2);
		for (long i = 0; i < 1800L * FS; i++) audio(0, 0, amp);
		printf("noise 30 min: frames %u, shown %u/%u\n", good + wrong, RX_Good(), RX_Seen());
		fails += good + wrong != 0;
	}
	{	/* the audio registers come back, also after two starts and a volume change */
		static const uint8_t A[] = { 0x2B, 0x43, 0x48, 0x54, 0x55, 0x75 };
		int bad = 0;
		RX_Stop();
		for (unsigned i = 0; i < sizeof A; i++) reg[A[i]] = (uint16_t)(0x1100 + i);
		RX_Start(RX_2400_X2);
		printf("2400 X2 regs: 58=%04X 59=%04X 5A=%04X 5D=%04X 70=%04X 72=%04X 2B=%04X 43=%04X 48=%04X\n", reg[0x58], reg[0x59], reg[0x5A], reg[0x5D], reg[0x70], reg[0x72], reg[0x2B], reg[0x43], reg[0x48]);
		RX_Start(RX_2400_X2); reg[0x48] = 0xB12F; RX_Tick(); bad += reg[0x48] != 0xB3F0; RX_Stop();
		for (unsigned i = 0; i < sizeof A; i++) bad += reg[A[i]] != 0x1100 + i;
		RX_Start(RX_2200_X2);
		printf("2200 X2 regs: 58=%04X 59=%04X 5A=%04X 5D=%04X 70=%04X 72=%04X\n", reg[0x58], reg[0x59], reg[0x5A], reg[0x5D], reg[0x70], reg[0x72]);
		RX_Stop();
		printf("audio registers put back: %s\n", bad ? "NO" : "yes"); fails += bad;
	}
	printf(fails ? "FAILED %d\n" : "ALL OK\n", fails);
	return fails;
}
