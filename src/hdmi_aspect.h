/*
 * hdmi_aspect.h - picture aspect ratio flag of the HDMI AVI InfoFrame.
 *
 * The video mode stays 640x480 @ 60 Hz (CEA VIC 1) in both cases; only the
 * "picture aspect ratio" bits M1:M0 of the AVI InfoFrame change, so a TV or
 * monitor can stretch the same 640x480 picture to 4:3 or to 16:9.
 *
 *   4:3   M1:M0 = 0:1     16:9   M1:M0 = 1:0       VIC (PB4) = 1 in both
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_HDMI_ASPECT_H
#define X16METAL_HDMI_ASPECT_H

/* Returns 1 when the AVI InfoFrame now carries VIC=1 and the requested aspect,
 * 0 when it could not be changed (no AVI packet: monitor in DVI mode or an
 * unexpected packet layout; nothing is written in that case).
 * Call from core 0 only; cheap enough to repeat once per second. */
#ifdef __cplusplus
extern "C" {
#endif
int HdmiAspectApply(unsigned wide /* 0 = 4:3, 1 = 16:9 */);
#ifdef __cplusplus
}
#endif

#endif
