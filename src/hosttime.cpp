/*
 * hosttime.cpp - see hosttime.h
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "hosttime.h"
#include "summertime.h"
#include <circle/timer.h>
#include <circle/time.h>

static int g_zone = 60, g_dst = 1;

static int offset(unsigned utc)
{
	return g_zone + SummerTimeMinutes(utc, g_zone, (TSummerRule) g_dst);
}

void HostTimeZone(int minutes, int dst)
{
	g_zone = minutes;
	g_dst = dst;
	CTimer::Get()->SetTimeZone(offset(CTimer::Get()->GetUniversalTime()));
}

bool HostTimeValid(void) { return CTimer::Get()->GetUniversalTime() > 1600000000; }   /* after 2020 */

void HostTimeUpdate(void)
{
	int o = offset(CTimer::Get()->GetUniversalTime());
	if (HostTimeValid() && CTimer::Get()->GetTimeZone() != o) {
		CTimer::Get()->SetTimeZone(o);
	}
}

void HostTimeGet(uint8_t d[7])
{
	CTime t;
	t.Set((time_t) CTimer::Get()->GetLocalTime());
	d[0] = (uint8_t) (t.GetYear() - 2000);
	d[1] = (uint8_t) t.GetMonth();
	d[2] = (uint8_t) t.GetMonthDay();
	d[3] = (uint8_t) (t.GetWeekDay() == 0 ? 7 : t.GetWeekDay());
	d[4] = (uint8_t) t.GetHours();
	d[5] = (uint8_t) t.GetMinutes();
	d[6] = (uint8_t) t.GetSeconds();
}

void HostTimeSetLocal(int year, int month, int day, int hour, int minute)
{
	static const int DAYS[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	int last = DAYS[month - 1] + (month == 2 && year % 4 == 0);
	CTime t;
	if (day > last) day = last;
	t.SetDate((unsigned) day, (unsigned) month, (unsigned) year);
	t.SetTime((unsigned) hour, (unsigned) minute, 0);
	unsigned local = (unsigned) t.Get();
	CTimer::Get()->SetTime(local - (unsigned) (offset(local) * 60), FALSE);
	HostTimeUpdate();
}
