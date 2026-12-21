/* The FSK receive functions of Open-UV5R-Mini (src/driver/bk4819.c, github.com/MegaTheLEGEND/Open-UV5R-Mini, same licence).
 * Copied, because the rest of that file needs the radio. */
static uint16_t s_flags;

/* Returns the flags of a pending interrupt (REG_0C bit 0), and clears it; 0 if none. */
uint16_t BK4819_TakeInterrupts(void)
{
	uint16_t f;

	if (!(BK4819_ReadRegister(BK4819_REG_0C) & 1u))
		return 0;
	BK4819_WriteRegister(BK4819_REG_02, 0);
	f = BK4819_ReadRegister(BK4819_REG_02);
	s_flags |= f;
	return f ? f : 0x8000u;
}

uint16_t BK4819_TakeFlags(uint16_t mask)
{
	uint16_t f;

	BK4819_TakeInterrupts();
	f = s_flags & mask;
	s_flags &= (uint16_t)~mask;
	return f;
}

void BK4819_FskRxOn(uint8_t mode, uint16_t sync_hi, uint16_t sync_lo, uint8_t len, uint8_t full_words)
{
	uint16_t r58 = mode ? (uint16_t)(4u << 10 | 3u << 1 | 1u)       /* FFSK 1200/2400 */
	                    : (uint16_t)(7u << 10 | 1u << 1 | 1u);      /* FFSK 1200/1800 */
	uint16_t r59 = 1u << 3;                                         /* 32-bit sync word, shortest preamble */

	if (!mode) {                         /* the values TA1JS's UV-K5 firmware receives Bell 202 APRS with, on air (RE-NOTES) */
		r58 |= 3u << 8 | 3u << 6;        /* RX gain 3; bits 7-6 = 3, as Beken's own examples have */
		r59 = 0;                         /* a 16-bit sync word, found in either polarity */
		BK4819_WriteRegister(BK4819_REG_71, 22714);   /* tone 1: 2200 Hz, its gain 0 */
	}
	BK4819_WriteRegister(BK4819_REG_70, mode ? 0x00E0 : 0x80E0);
	BK4819_WriteRegister(BK4819_REG_72, 0x3065);
	BK4819_WriteRegister(BK4819_REG_58, (uint16_t)(1u << 13 | r58));
	BK4819_WriteRegister(BK4819_REG_5A, sync_hi);
	BK4819_WriteRegister(BK4819_REG_5B, sync_lo);
	BK4819_WriteRegister(BK4819_REG_5C, mode ? 0x5625 : 0xAA30);   /* no CRC of its own */
	BK4819_WriteRegister(BK4819_REG_5D, (uint16_t)((len - (mode ? 0u : 1u)) << 8));
	BK4819_WriteRegister(BK4819_REG_5E, (uint16_t)(64u << 3 | (full_words & 7u)));
	BK4819_WriteRegister(BK4819_REG_59, (uint16_t)(0x4000u | r59));
	BK4819_WriteRegister(BK4819_REG_59, (uint16_t)(0x1000u | r59));
	BK4819_WriteRegister(BK4819_REG_3F, (uint16_t)(BK4819_ReadRegister(BK4819_REG_3F) | BK4819_INT_FSK_RX));
	s_flags &= (uint16_t)~BK4819_INT_FSK_RX;
}

void BK4819_FskRxOff(void)
{
	BK4819_WriteRegister(BK4819_REG_59, 0x4000);
	BK4819_WriteRegister(BK4819_REG_58, 0);
	BK4819_WriteRegister(BK4819_REG_70, 0);
	BK4819_WriteRegister(BK4819_REG_3F, (uint16_t)(BK4819_ReadRegister(BK4819_REG_3F) & ~BK4819_INT_FSK_RX));
	s_flags &= (uint16_t)~BK4819_INT_FSK_RX;
}

/* the FSK interrupts are still enabled (RADIO_Apply and the DTMF decoder write REG_3F) */
bool BK4819_FskRxArmed(void)
{
	return (BK4819_ReadRegister(BK4819_REG_3F) & BK4819_INT_FSK_RX) == BK4819_INT_FSK_RX &&
	       (BK4819_ReadRegister(BK4819_REG_58) & 1u);
}

uint16_t BK4819_FskRead(void)
{
	return BK4819_ReadRegister(BK4819_REG_5F);
}

