/* pi5sound.h - Pi 5: the clock of the HDMI sound */
#ifndef X16METAL_PI5SOUND_H
#define X16METAL_PI5SOUND_H

/* Circle tells the display how to make the clock of the sound (the CTS) from a clock of the
 * firmware that on the Pi 5 is not the pixel clock (at 1080p, 324 MHz for 148.5): the display
 * plays it badly. Found and fixed first in ZXMetalCircle. refresh_ns: a refresh, as measured,
 * from which the pixel clock comes. Called now and then: it only writes when it is wrong. */
void Pi5SoundClock(unsigned refresh_ns, unsigned rate);

/* the port that shows the picture: Circle's sound only comes out of HDMI 0 */
bool Pi5OnHDMI1(void);

#endif
