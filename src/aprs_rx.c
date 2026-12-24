/* APRS X2: receive at two samples a bit.
 *
 * The method is @jpontius' (KD8IAY), measured on an NRFB radio and written up in Open-UV5R-Mini issue 164; his TNC BLE
 * (github.com/jpontius/uv5r-mini-apps) is where the register values and the window handling come from. The chip syncs on
 * noise and its bit clock then runs free, so at 1200 its samples land anywhere in the bits. At 2400 one of every two
 * samples is near the middle of a bit: both streams are decoded, and the FCS says which one was right.
 *
 * Some senders need more. With a Retevis on OpenGD77 a few metres away, every run of one tone two bits or longer came out
 * one sample short (the other tone exact): each such run turns the phase over, and neither stream gets a frame through.
 * Two more streams take the bits from how long each run of a tone lasts instead, an odd run rounded up for one tone and
 * down for the other, one stream for each tone. They decoded that sender's frames bit for bit, and add nothing to the
 * phase streams on clean direwolf recordings, where the phase streams do better.
 *
 * RX_2400_X2 adds the modem mode and audio filters of Open-UV5R-Mini pull request 103 (@mjrsnyder), which decoded a
 * station on an NRF V0.27 where the 1200/2200 mode gave nothing. */
#include "app/userapp.h"
#include "app/monitor.h"
#include "app/scratch.h"
#include "driver/bk4819.h"
#include "radio/fskrx.h"
#include "aprs_rx.h"

#define CLOCK_X2      24778u             /* REG_72: 2400 Hz as a tone word */
#define WINDOW_LONG   0x00E0u            /* REG_5D bits 7-5: windows of about 2042 bytes instead of 250 */
#define SYNC_X2       0xFFFCu            /* two flags as they look at two samples a bit */
#define GAIN_FULL     0x03F0u            /* REG_48: receive gain open, speaker gain down */
#define FRAME_MAX     332u
#define FRAME_MIN     18u                /* two addresses, control, one byte, FCS */
#define ORDERS        4u                 /* bit 0: low bit first, bit 1: high byte first */
#define KINDS         4u                 /* phase 0, phase 1, runs with tone 0 rounded up, runs with tone 1 up */
#define STREAMS       (ORDERS * KINDS)
#define RUN_BITS_MAX  8u                 /* a longer run is an abort anyway */
#define LEVEL_MS      500u
#define FLAG_BITS     7u                 /* of a flag's 8 bits, those stored before it is recognised */
#define PREAMBLE      3u                 /* flags in a row: noise gives two of them about twice a minute */
#define SAME_MS       3000u
#define GAP_MS        500u
#define TAIL_MS       300u               /* flags this soon after a good frame are the end of it */
#define BUSY_MS       1500u
#define WINDOW_MS     5000u
#define QUIET_MS      300u
#define FIFO_MS       53u                /* 8 words at two samples a bit */
#define SLOW_MS       30u
#define FULL_WORDS    4u                 /* what the firmware reads at an "almost full" interrupt */
#define FCS_GOOD      0xF0B8u            /* what the CRC leaves over a frame and its FCS */
#define FCS_POLY      0x8408u

typedef struct {
	uint16_t nb;                         /* bits since the last flag */
	uint8_t  level, ones, flags;
	uint8_t  run_level, run_n;           /* the run streams: the tone now and for how many samples */
	bool     in, tail;                   /* tail: the flags now are those after a frame, not a preamble */
	uint8_t  buf[FRAME_MAX];
} Stream_t;

static const uint8_t AF_REG[] = { 0x2B, 0x43, 0x48, 0x54, 0x55, 0x75 };
#define AF_N (sizeof AF_REG)

static Stream_t *s_stream;               /* [STREAMS], in the scratch RAM: order * KINDS + kind */
static RxFrame_t s_frame_cb;
static uint16_t  s_af[AF_N];
static uint16_t  s_words, s_syncs, s_last_fcs;
static uint16_t  s_seen, s_good;
static uint32_t  s_last_ms, s_flag_ms, s_open_ms, s_carrier_ms, s_tick_ms;
static uint8_t   s_profile;
static bool      s_on, s_af_saved, s_raw;
static uint32_t  s_level_ms;

static bool x2(void) { return s_profile <= RX_2400_X2; }

static uint16_t crc_step(uint16_t c) { return (uint16_t)(c & 1u ? c >> 1 ^ FCS_POLY : c >> 1); }

static uint16_t crc(const uint8_t *p, unsigned n)
{
	uint16_t c = 0xFFFFu;

	while (n--) {
		c ^= *p++;
		for (unsigned k = 0; k < 8u; k++)
			c = crc_step(c);
	}
	return c;
}

/* One wrong tone sample is two wrong bits side by side once NRZI is undone. left: what the CRC left over the n bytes,
 * xor FCS_GOOD. False if no such pair explains it. */
static bool mend(uint8_t *p, unsigned n, uint16_t left)
{
	uint16_t a = FCS_POLY;               /* what one wrong bit k leaves, from the last bit back */

	for (unsigned k = n * 8u - 1u; k; k--) {
		uint16_t b = crc_step(a);

		if ((uint16_t)(a ^ b) == left) {
			p[k >> 3] ^= (uint8_t)(1u << (k & 7u));
			p[(k - 1u) >> 3] ^= (uint8_t)(1u << ((k - 1u) & 7u));
			return true;
		}
		a = b;
	}
	return false;
}

/* Mending fits about one damaged frame in 80 by chance, noise too: what it gives must also look like an APRS packet. */
static bool looks_aprs(const uint8_t *p, unsigned n)
{
	unsigned i = 0;

	do {
		if (i + 9u > n || i >= 70u)
			return false;
		for (unsigned k = 0; k < 6u; k++) {
			char c = (char)(p[i + k] >> 1);

			if ((p[i + k] & 1u) || !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c == ' ' && k)))
				return false;
		}
		i += 7u;
	} while (!(p[i - 1u] & 1u));
	if (i < 14u || p[i] != 0x03u || p[i + 1u] != 0xF0u)
		return false;
	for (i += 2u; i < n; i++)            /* 0x1C to 0x1F and 0x7F: Mic-E */
		if ((p[i] < 0x1Cu || p[i] > 0x7Fu) && p[i] != '\r' && p[i] != '\n')
			return false;
	return true;
}

static void frame(uint8_t *p, unsigned n)
{
	uint16_t left = (uint16_t)(crc(p, n) ^ FCS_GOOD), fcs;
	uint32_t now = SYSTEM_Ms();

	if (left && !(mend(p, n, left) && looks_aprs(p, n - 2u)))
		return;
	fcs = (uint16_t)(p[n - 2u] | p[n - 1u] << 8);
	if (s_good && fcs == s_last_fcs && now - s_last_ms < SAME_MS)
		return;                          /* the other stream's copy */
	s_last_fcs = fcs;
	s_last_ms = now;
	s_flag_ms = 0;                       /* the packet is in: the screen may be drawn */
	s_good++;
	s_frame_cb(p, n - 2u);
}

static void flag(Stream_t *s)
{
	unsigned bits = s->nb - FLAG_BITS;

	if (!s->in || s->nb < FLAG_BITS) {
		s->flags = 0;
		s->tail = false;
	} else if (!bits) {
		if (s->flags < PREAMBLE)
			s->flags++;
		if (s->flags >= PREAMBLE) {
			uint32_t now = SYSTEM_Ms();

			if (!s->tail && now - s_last_ms > TAIL_MS) {
				if (now - s_flag_ms > GAP_MS)
					s_seen++;
				s_flag_ms = now;
			}
		}
	} else {
		s->flags = 0;
		s->tail = bits >= FRAME_MIN * 8u;
		if (s->tail && !(bits & 7u))
			frame(s->buf, bits >> 3);
	}
	s->in = true;
	s->nb = 0;
	s->ones = 0;
}

static void store(Stream_t *s, unsigned bit)
{
	if (!s->in)
		return;
	if (s->nb >= FRAME_MAX * 8u) {
		s->in = false;
		return;
	}
	if (!(s->nb & 7u))
		s->buf[s->nb >> 3] = 0;
	s->buf[s->nb >> 3] |= (uint8_t)(bit << (s->nb & 7u));
	s->nb++;
}

static void sample(Stream_t *s, unsigned level)
{
	bool one = level == s->level;        /* NRZI */

	s->level = (uint8_t)level;
	if (one) {
		if (s->ones < 7u)
			s->ones++;
		if (s->ones == 7u)
			s->in = false;
		else
			store(s, 1);
	} else if (s->ones == 6u)
		flag(s);
	else {
		if (s->ones != 5u)               /* after five 1s: stuffed by the sender */
			store(s, 0);
		s->ones = 0;
	}
}

/* A run stream: a run of n samples of a tone is n / 2 bits, an odd n rounded up if the tone is `up`. */
static void run_sample(Stream_t *s, unsigned level, unsigned up)
{
	unsigned bits;

	if (level == s->run_level) {
		if (s->run_n < 0xFFu)
			s->run_n++;
		return;
	}
	bits = (s->run_n + (s->run_level == up ? 1u : 0u)) >> 1;
	if (s->run_n && !bits)
		bits = 1;                        /* a single sample: still a change */
	if (bits > RUN_BITS_MAX)
		bits = RUN_BITS_MAX;
	while (bits--)
		sample(s, s->run_level);         /* the first is a change, the rest are not */
	s->run_level = (uint8_t)level;
	s->run_n = 1;
}

static void streams_reset(void)
{
	for (unsigned k = 0; k < STREAMS; k++) {
		s_stream[k].in = s_stream[k].tail = false;
		s_stream[k].ones = s_stream[k].flags = 0;
		s_stream[k].run_n = 0;
		s_stream[k].nb = 0;
	}
}

static void af_put_back(void)
{
	if (s_af_saved)
		for (unsigned i = 0; i < AF_N; i++)
			BK4819_WriteRegister(AF_REG[i], s_af[i]);
	s_af_saved = false;
}

static void af_open(void)
{
	static const uint16_t VALUE[AF_N] = { 0x0700, 0x7E2C, 0xB000u | GAIN_FULL, 0x9009, 0x31A9, 0xF50B };

	for (unsigned i = 0; i < AF_N; i++) {
		if (!s_af_saved)
			s_af[i] = BK4819_ReadRegister(AF_REG[i]);
		BK4819_WriteRegister(AF_REG[i], i ? VALUE[i] : (uint16_t)(s_af[0] | VALUE[0]));
	}
	s_af_saved = true;
}

/* The firmware's receiver arms the modem by itself (after each window, and when RADIO_Apply took the chip) and always
 * with its own clock and window, so ours go in again after it. */
static void chip_x2(void)
{
	uint16_t window = BK4819_ReadRegister(0x5D), r59;

	if (!(BK4819_ReadRegister(0x58) & 1u))
		return;
	if ((window & WINDOW_LONG) == WINDOW_LONG && BK4819_ReadRegister(0x72) == CLOCK_X2) {
		if (s_profile == RX_2400_X2 && (BK4819_ReadRegister(0x48) & 0x03FFu) != GAIN_FULL)
			BK4819_WriteRegister(0x48, 0xB000u | GAIN_FULL);   /* the volume was set */
		return;
	}
	if (s_profile == RX_2400_X2) {
		BK4819_WriteRegister(0x70, 0);
		BK4819_WriteRegister(0x58, 0x33C3);
		af_open();
	}
	r59 = (uint16_t)(BK4819_ReadRegister(0x59) & 0x00FFu);
	BK4819_WriteRegister(0x72, CLOCK_X2);
	BK4819_WriteRegister(0x5D, (uint16_t)(window | WINDOW_LONG));
	BK4819_WriteRegister(0x59, (uint16_t)(0x4000u | r59));   /* empty the FIFO, then receive */
	BK4819_WriteRegister(0x59, (uint16_t)(0x1000u | r59));
}

/* A window can end in the middle of a packet, and the chip finds no new sync while a strong signal is on: an old one is
 * started again while the channel is quiet. */
static void window_tick(void)
{
	uint32_t now = SYSTEM_Ms();

	if (RADIO_Carrier())
		s_carrier_ms = now;
	if (now - s_open_ms < WINDOW_MS || now - s_carrier_ms < QUIET_MS || RX_Busy())
		return;
	s_open_ms = now;
	FSKRX_Start(0);
}

static void log_level(const char *what)
{
	char t[40], *o = t;

	if (!s_raw)
		return;
	o = Put(PutInt(Put(o, what), (int)s_profile), " ");
	o = Put(PutInt(o, (int)(SYSTEM_Ms() & 0xFFFFFFu)), " ");
	o = Put(PutInt(o, (int)RADIO_Rssi() / 2 - 160), RADIO_Carrier() ? " open" : " shut");
	MON_Event("x2", t);
}

static void log_words(const uint16_t *w, unsigned n)
{
	static const char HEX[] = "0123456789ABCDEF";
	char t[2 + FSKRX_RAW * 4u + 1u], *o = Put(t, "w ");

	while (n--) {
		for (int s = 12; s >= 0; s -= 4)
			*o++ = HEX[*w >> s & 15u];
		w++;
	}
	*o = 0;
	MON_Event("x2", t);
}

/* The firmware reads 4 words at each "almost full" interrupt. After a long gap between ticks (a screen redraw) more than
 * that stay in the FIFO, the interrupt never comes again, and the firmware only starts over 400 ms later. Between packets
 * starting over at once costs nothing; in one, only when the FIFO has overflowed anyway. */
static void gap_tick(void)
{
	uint32_t now = SYSTEM_Ms(), gap = now - s_tick_ms;

	s_tick_ms = now;
	if (gap <= (RX_Busy() ? FIFO_MS : SLOW_MS))
		return;
	s_open_ms = now;
	streams_reset();
	log_level("gap");
	FSKRX_Start(0);
}

static void words_tick(void)
{
	const FskRxStat_t *st = FSKRX_Stat();
	uint16_t w[FSKRX_RAW];
	unsigned n, fresh;

	if (st->syncs != s_syncs) {
		s_syncs = st->syncs;
		s_open_ms = SYSTEM_Ms();
		streams_reset();
		log_level("sync");
	}
	fresh = (uint16_t)(st->words - s_words);
	if (!fresh)
		return;
	s_words = st->words;
	n = FSKRX_Raw(w);
	if (s_raw)
		log_words(w + (fresh < n ? n - fresh : 0u), fresh < n ? fresh : n);
	/* More than one interrupt's worth: the firmware emptied the FIFO at the end of a window and read on. An empty FIFO
	 * gives its last word again and again, and 1 of 3 such runs seen on an NRF looked like a preamble. */
	if (fresh > FULL_WORDS) {
		streams_reset();
		return;
	}
	/* An NRFB gives the low byte first, its high bit first. No order can be told from the preamble: a flag is 16 samples,
	 * a word, and looks like a flag in all of them. */
	for (unsigned i = n - fresh; i < n; i++)
		for (unsigned o = 0; o < ORDERS; o++) {
			Stream_t *s = &s_stream[o * KINDS];

			for (unsigned k = 0; k < 16u; k++) {
				unsigned level = w[i] >> (k ^ (o & 1u ? 0u : 7u) ^ (o & 2u ? 8u : 0u)) & 1u;

				sample(&s[k & 1u], level);
				run_sample(&s[2], level, 0);
				run_sample(&s[3], level, 1);
			}
		}
}

void RX_Open(RxFrame_t got)
{
	uint32_t len = 0;

	s_stream = (Stream_t *)(void *)SCRATCH_Get(&len);
	s_frame_cb = got;
}

void RX_Start(uint8_t profile)
{
	const FskRxStat_t *st = FSKRX_Stat();

	RX_Stop();
	if (profile != s_profile)
		s_seen = s_good = 0;
	s_profile = profile;
	s_words = st->words;
	s_syncs = st->syncs;
	s_open_ms = s_tick_ms = SYSTEM_Ms();
	streams_reset();
	FSKRX_SetSync(x2() ? SYNC_X2 : 0, x2() ? SYNC_X2 : 0);
	FSKRX_Start(profile == RX_2400);
	if (x2())
		chip_x2();
	s_on = true;
}

void RX_Stop(void)
{
	s_on = false;
	FSKRX_Stop();
	FSKRX_SetSync(0, 0);                 /* kept by the system: the next app would get ours */
	af_put_back();
}

void RX_Tick(void)
{
	const uint8_t *f;
	unsigned n;

	if (!s_on)
		return;
	n = FSKRX_Poll(&f);
	if (!x2()) {
		uint16_t syncs = FSKRX_Stat()->syncs;

		s_seen = (uint16_t)(s_seen + (uint16_t)(syncs - s_syncs));
		s_syncs = syncs;
		if (n) {
			s_good++;
			s_frame_cb(f, n);
		}
		return;
	}
	gap_tick();
	window_tick();
	chip_x2();
	words_tick();
	if (SYSTEM_Ms() - s_level_ms >= LEVEL_MS) {
		s_level_ms = SYSTEM_Ms();
		log_level("level");
	}
}

bool RX_Monitor(const char *a)
{
	if (a[0] == 's') {
		char t[60], *o = Put(PutInt(Put(t, "@x2 mode "), (int)s_profile), " good ");

		o = Put(PutInt(o, (int)RX_Good()), " seen ");
		o = Put(PutInt(o, (int)RX_Seen()), " syncs ");
		PutInt(o, FSKRX_Stat()->syncs);
		MON_Line(t);
		return true;
	}
	if (a[0] == 'r' && a[1] == 'a' && a[2] == 'w' && a[3] == ' ') {
		s_raw = a[4] == '1';
		return true;
	}
	return false;
}

bool RX_Busy(void) { return s_on && x2() && s_flag_ms && SYSTEM_Ms() - s_flag_ms < BUSY_MS; }

unsigned RX_Seen(void) { return s_seen > s_good ? s_seen : s_good; }
unsigned RX_Good(void) { return s_good; }
