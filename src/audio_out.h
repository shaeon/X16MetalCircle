/* audio_out.h - PWM (3.5mm jack) or HDMI audio fed from the emulator's mixer */
#ifndef X16METAL_AUDIO_OUT_H
#define X16METAL_AUDIO_OUT_H

#include <circle/interrupt.h>
#include <circle/sound/pwmsoundbasedevice.h>
#include <circle/sound/hdmisoundbasedevice.h>

class CX16PWMSound : public CPWMSoundBaseDevice
{
public:
	CX16PWMSound(CInterruptSystem *pInterrupt, unsigned nRate);
protected:
	unsigned GetChunk(u32 *pBuffer, unsigned nChunkSize);
private:
	int m_nRange;
};

class CX16HDMISound : public CHDMISoundBaseDevice
{
public:
	CX16HDMISound(CInterruptSystem *pInterrupt);
protected:
	unsigned GetChunk(u32 *pBuffer, unsigned nChunkSize);
};

#define X16_PWM_RATE  48828   /* the PWM clock divides to exactly this */
#define X16_HDMI_RATE 48000

#endif
