/*
 * audio_out.cpp - GetChunk() runs in the sound IRQ on core 0 and pulls
 * ready-made samples from the machine's audio ring (audio_pull in audio.c).
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "audio_out.h"

extern "C" {
#include "audio.h"
}

#define CHUNK_WORDS 1024      /* 512 stereo frames, about 10 ms */

CX16PWMSound::CX16PWMSound(CInterruptSystem *pInterrupt, unsigned nRate)
:	CPWMSoundBaseDevice(pInterrupt, nRate, CHUNK_WORDS),
	m_nRange(GetRangeMax())
{
}

unsigned CX16PWMSound::GetChunk(u32 *pBuffer, unsigned nChunkSize)
{
	int16_t tmp[CHUNK_WORDS];
	unsigned frames = nChunkSize / 2;
	if (frames * 2 > CHUNK_WORDS) {
		frames = CHUNK_WORDS / 2;
	}
	audio_pull(tmp, frames);
	for (unsigned i = 0; i < frames * 2; i++) {
		pBuffer[i] = (u32) (((int) tmp[i] + 32768) * (long long) m_nRange / 65536);
	}
	return frames * 2;
}

CX16HDMISound::CX16HDMISound(CInterruptSystem *pInterrupt)
:	CHDMISoundBaseDevice(pInterrupt, X16_HDMI_RATE, 384 * 4)
{
}

unsigned CX16HDMISound::GetChunk(u32 *pBuffer, unsigned nChunkSize)
{
	static int16_t tmp[384 * 4];
	unsigned frames = nChunkSize / 2;
	if (frames * 2 > 384 * 4) {
		frames = 384 * 2;
	}
	audio_pull(tmp, frames);
	for (unsigned i = 0; i < frames * 2; i++) {
		/* 16 -> 24 bit, IEC958 framing: 192 frames per block */
		pBuffer[i] = ConvertIEC958Sample((u32) ((int) tmp[i] << 8), (i / 2) % 192);
	}
	return frames * 2;
}
