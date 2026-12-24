/*
 * hdmi_aspect.cpp - patch the AVI InfoFrame that the firmware put into the HDMI
 * block's packet RAM (BCM2835/2837 "vc4" HDMI controller, same layout as the
 * Linux vc4_hdmi driver uses).
 *
 *   RAM_PACKET_CONFIG  +0x0A0   bit 16 = packet RAM on, bit N = packet N is sent
 *   RAM_PACKET_STATUS  +0x0A4   bit N  = packet N is being sent
 *   RAM_PACKET_START   +0x400   packet N at +0x24*N, where N = InfoFrame type - 0x80
 *                               (AVI = type 0x82 = packet 2)
 *
 * The packet bytes are stored 7 per group: bytes 0..2 in the low three bytes of
 * one word, bytes 3..6 in the next word.  Packet layout (17 bytes):
 *   [0] type 0x82   [1] version   [2] length 13   [3] checksum
 *   [4] PB1   [5] PB2 (C1 C0 M1 M0 R3..R0)   [6] PB3   [7] PB4 = VIC   ...
 *
 * The packet is only touched when it looks exactly like a valid AVI InfoFrame
 * (type, length, correct checksum); otherwise nothing is written.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "hdmi_aspect.h"
#include <circle/bcm2835.h>
#include <circle/memio.h>
#include <circle/timer.h>
#include <circle/types.h>

#if defined(RASPPI) && RASPPI == 4          /* HDMI0 of the BCM2711: other offsets, packet RAM apart */
#define RAM_PACKET_CONFIG  (ARM_HDMI_BASE + 0x0BC)
#define RAM_PACKET_STATUS  (ARM_HDMI_BASE + 0x0C4)
#define RAM_PACKET_START   ARM_RAM_BASE
#else
#define RAM_PACKET_CONFIG  (ARM_HDMI_BASE + 0x0A0)
#define RAM_PACKET_STATUS  (ARM_HDMI_BASE + 0x0A4)
#define RAM_PACKET_START   (ARM_HDMI_BASE + 0x400)
#endif
#define PACKET_STRIDE      0x24
#define PACKET_RAM_ON      (1u << 16)
#define AVI_PACKET         2u                 /* InfoFrame type 0x82 - 0x80 */

#if defined(RASPPI) && RASPPI >= 5
/* here the display controller gives the picture its shape: CX16Display::SetPicture() */
int HdmiAspectApply(unsigned) { return 1; }
#else

static bool WaitStatus(u32 mask, bool set)
{
	u32 t0 = CTimer::GetClockTicks();
	while (((read32(RAM_PACKET_STATUS) & mask) != 0) != set) {
		if (CTimer::GetClockTicks() - t0 > 100000) {      /* 100 ms */
			return false;
		}
	}
	return true;
}

int HdmiAspectApply(unsigned wide)
{
#if defined(RASPPI) && RASPPI == 4
	/* 4:3 is what the firmware sends by itself for this mode. Do not touch the block
	 * until 16:9 is asked for: with the monitor on the other connector (HDMI1) this
	 * one can be without a clock, and reading it would hang the Pi. */
	static bool s_bTouched = false;
	if (!wide && !s_bTouched) {
		return 1;
	}
	s_bTouched = true;
#endif
	const uintptr slot = RAM_PACKET_START + PACKET_STRIDE * AVI_PACKET;
	const u32 bit = 1u << AVI_PACKET;

	u32 cfg = read32(RAM_PACKET_CONFIG);
	if (!(cfg & PACKET_RAM_ON) || !(cfg & bit)) {
		return 0;                                         /* no AVI InfoFrame is being sent (DVI mode?) */
	}

	u32 w[5];
	for (unsigned i = 0; i < 5; i++) {
		w[i] = read32(slot + 4 * i);
	}
	u8 b[17];
	b[0] = w[0] & 0xFF;  b[1] = (w[0] >> 8) & 0xFF;  b[2] = (w[0] >> 16) & 0xFF;
	b[3] = w[1] & 0xFF;  b[4] = (w[1] >> 8) & 0xFF;  b[5] = (w[1] >> 16) & 0xFF;  b[6] = (w[1] >> 24) & 0xFF;
	b[7] = w[2] & 0xFF;  b[8] = (w[2] >> 8) & 0xFF;  b[9] = (w[2] >> 16) & 0xFF;
	b[10] = w[3] & 0xFF; b[11] = (w[3] >> 8) & 0xFF; b[12] = (w[3] >> 16) & 0xFF; b[13] = (w[3] >> 24) & 0xFF;
	b[14] = w[4] & 0xFF; b[15] = (w[4] >> 8) & 0xFF; b[16] = (w[4] >> 16) & 0xFF;

	unsigned sum = 0;
	for (unsigned i = 0; i < 17; i++) {
		sum += b[i];
	}
	if (b[0] != 0x82 || b[2] != 13 || (sum & 0xFF) != 0) {
		return 0;                                         /* not the packet we expect: leave it alone */
	}

	const u8 m = wide ? 0x20 : 0x10;                      /* M1:M0 = 10 (16:9) or 01 (4:3), PB2 bits 5:4 */
	const u8 pb2 = (u8) ((b[5] & ~0x30) | m);
	if (pb2 == b[5] && b[7] == 1) {
		return 1;                                         /* already correct */
	}
	b[5] = pb2;
	b[7] = 1;                                             /* VIC 1 = 640x480 @ 60 Hz */
	b[3] = 0;
	sum = 0;
	for (unsigned i = 0; i < 17; i++) {
		sum += b[i];
	}
	b[3] = (u8) (0x100 - (sum & 0xFF));

	/* same sequence as the Linux driver: stop the packet, rewrite it, start it again */
	write32(RAM_PACKET_CONFIG, cfg & ~bit);
	if (!WaitStatus(bit, false)) {
		write32(RAM_PACKET_CONFIG, cfg);
		return 0;
	}
	write32(slot + 4, (u32) b[3] | ((u32) b[4] << 8) | ((u32) b[5] << 16) | ((u32) b[6] << 24));
	write32(slot + 8, (u32) b[7] | ((u32) b[8] << 8) | ((u32) b[9] << 16));
	write32(RAM_PACKET_CONFIG, read32(RAM_PACKET_CONFIG) | bit);
	WaitStatus(bit, true);
	return 1;
}
#endif
