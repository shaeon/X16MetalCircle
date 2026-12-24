/*
 * pi5sound.cpp - see pi5sound.h
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "pi5sound.h"

#if RASPPI >= 5
#include "pi5plane.h"
#include "kms/pi5/regs.h"
extern "C" {
#include "platform.h"
}
#include <circle/logger.h>
#include <circle/memio.h>

using namespace kms;

bool Pi5OnHDMI1(void)
{
	Hvs *h = CPi5Plane::Get()->GetHvs();
	return h && h->Port() == 1;
}

/* the usual pixel clocks, which the measure only has to tell apart (59.94 Hz is a 1000/1001 less) */
static u64 nominal(u64 measured)
{
	static const unsigned KHZ[] = { 25175, 25200, 40000, 65000, 74250, 85500, 108000, 119000, 146250, 148500, 154000, 241500, 297000, 594000 };
	for (unsigned i = 0; i < sizeof KHZ / sizeof KHZ[0]; i++) {
		for (unsigned k = 0; k < 2; k++) {
			const u64 hz = k ? (u64) KHZ[i] * 1000000 / 1001 : (u64) KHZ[i] * 1000;
			const u64 d = hz > measured ? hz - measured : measured - hz;
			if (d < hz / 5000) {              /* 200 ppm */
				return hz;
			}
		}
	}
	return measured;
}

void Pi5SoundClock(unsigned refresh_ns, unsigned rate)
{
	Hvs *h = CPi5Plane::Get()->GetHvs();
	if (!h || h->Port() != 0 || !refresh_ns) {
		return;
	}
	const uintptr core = FromBus(Ports[0].core), v = FromBus(Ports[0].pv);
	const u32 crp = read32(core + hdmi::CrpCfg);
	if (!(crp & Bit(24))) {
		return;                                   /* the sound has not started */
	}
	const u32 ha = read32(v + pv::HorzA), hb = read32(v + pv::HorzB), va = read32(v + pv::VertA), vb = read32(v + pv::VertB);
	const unsigned active = GetField(hb, 15, 0);
	if (!active) {
		return;
	}
	const unsigned ppc = h->Width() > active ? 2 : 1;       /* the firmware can run it at two pixels a clock */
	const u64 across = (u64) (GetField(ha, 31, 16) + GetField(ha, 15, 0) + GetField(hb, 31, 16) + active) * ppc;
	const u64 down = GetField(va, 31, 16) + GetField(va, 15, 0) + GetField(vb, 31, 16) + GetField(vb, 15, 0);
	const u64 measured = across * down * 1000000000ull / refresh_ns, hz = nominal(measured);
	if (hz < 20000000 || hz > 700000000) {
		return;
	}
	const u32 n = crp & 0xFFFFF;
	const u32 cts = (u32) ((hz * n + 64ull * rate) / (128ull * rate));
	const u32 now = read32(core + hdmi::Cts0);
	if (now == cts && read32(core + hdmi::Cts1) == cts) {
		return;
	}
	write32(core + hdmi::Cts0, cts);
	write32(core + hdmi::Cts1, cts);
	CLogger::Get()->Write("sound", LogNotice, "%ux%u with totals %ux%u, pixel clock %u kHz (measured %u): CTS %u, it was %u",
	                      h->Width(), h->Height(), (unsigned) across, (unsigned) down, (unsigned) (hz / 1000),
	                      (unsigned) (measured / 1000), cts, now);
}
#else
void Pi5SoundClock(unsigned, unsigned) {}
bool Pi5OnHDMI1(void) { return false; }
#endif
