#pragma once
#include <circle/types.h>
struct CTimer { static u32 GetClockTicks() { static u32 t = 0; return t += 10; } };
