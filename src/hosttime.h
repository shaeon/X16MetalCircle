/* hosttime.h - the Pi's idea of the time: set from the network (NTP) or in the menu */
#ifndef X16METAL_HOSTTIME_H
#define X16METAL_HOSTTIME_H
#include <stdint.h>

/* time zone in minutes east of UTC; dst: 0 = none, 1 = Europe, 2 = always one hour, 3 = USA */
void HostTimeZone(int minutes, int dst);
bool HostTimeValid(void);
/* local time as the X16's clock chip wants it: year-2000, month, day, weekday 1-7, h, m, s */
void HostTimeGet(uint8_t d[7]);
void HostTimeSetLocal(int year, int month, int day, int hour, int minute);
/* once a second: follows the beginning and end of summer time */
void HostTimeUpdate(void);

#endif
