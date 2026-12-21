/* APRS X2: packets from the BK4819's FSK modem, decoded by the app itself (aprs_rx.c). */
#ifndef APRS_RX_H
#define APRS_RX_H

#include <stdbool.h>
#include <stdint.h>

enum { RX_2200_X2, RX_2400_X2, RX_2200, RX_2400, RX_PROFILES };

/* frame: without its FCS, valid only during the call */
typedef void (*RxFrame_t)(const uint8_t *frame, unsigned len);

/* Takes the scratch RAM, which ends any background app: only from the app's enter(), never from its background tick. */
void RX_Open(RxFrame_t got);
void RX_Start(uint8_t profile);
/* Puts the audio registers back; the caller still has to RADIO_Apply() if it goes on receiving. */
void RX_Stop(void);
void RX_Tick(void);

/* A transmission is coming in. The chip's FIFO holds 8 words, 53 ms at two samples a bit, so a screen redraw (about
 * 80 ms) loses part of the packet. */
bool RX_Busy(void);

/* Transmissions whose preamble was recognised (the firmware's own profiles: sync words, mostly noise), and good frames. */
unsigned RX_Seen(void);
unsigned RX_Good(void);

/* gMonApp, the cable's "!app ...": "stat", "raw 1" (what the modem gives, as "#x2" lines) and "raw 0". */
bool RX_Monitor(const char *args);

#endif
