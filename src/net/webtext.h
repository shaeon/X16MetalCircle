/*
 * webtext.h - the texts of the web page: written in Spanish, translated by T() when the
 * language of the menu is English
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_WEBTEXT_H
#define X16METAL_WEBTEXT_H
#include "../lang.h"
#define N_(text) text                        /* a text that goes through T() later */
const char *T(const char *es);
#endif
