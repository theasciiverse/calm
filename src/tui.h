/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * The explorer in the terminal (tui.c).
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */
#ifndef TUI_H
#define TUI_H
#include "calm.h"

/* runs the explorer from the scene s (named name, or ""); the blitter as
   -blitter names it, or NULL; tour: start with the tour */
int tui_main (const struct scene *s, const char *name, const char *blitter, int tour);
#endif
