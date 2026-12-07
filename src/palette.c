/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * The named palettes, the same nine as XaoS's (src/filter/palette.c in
 * the Asciiverse XaoS), so the sisters share their colours. Each is a
 * closed loop of colour stops, so a palette has no seam where it wraps.
 * Viridis and Magma are perceptual ramps (matplotlib's, by Stefan van der
 * Walt, Nathaniel Smith and Eric Firing, CC0); they go up and come back
 * down to close the loop.
 *
 * Copyright (C) 1996 Jan Hubicka, Thomas Marsh and the XaoS contributors;
 * named palettes 2026 Asciiverse.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */
#include <math.h>
#include <string.h>
#include "calm.h"

#define MAXSTOPS 20
struct namedpalette
{
    int nstops;
    int mirror;                 /* go back down the stops instead of wrapping */
    unsigned char stops[MAXSTOPS][3];
};

const char *const palettenames[NPALETTES + 1] = {
    "Ember", "Ice", "Nebula", "Ocean", "Gold", "Forest", "Sunset", "Magma", "Viridis", NULL
};

/* the names place files use */
const char *const palettekeys[NPALETTES + 1] = {
    "ember", "ice", "nebula", "ocean", "gold", "forest", "sunset", "magma", "viridis", NULL
};

static const struct namedpalette namedpalettes[NPALETTES] = {
    /* Ember: coals to white heat and back */
    {8, 0, {{4, 0, 0}, {70, 6, 0}, {170, 34, 2}, {235, 105, 12}, {255, 190, 60}, {255, 245, 200}, {240, 140, 30}, {130, 24, 2}}},
    /* Ice: polar night to frost */
    {8, 0, {{2, 6, 22}, {12, 42, 96}, {40, 110, 180}, {130, 200, 238}, {236, 250, 255}, {120, 186, 228}, {32, 82, 150}, {8, 22, 56}}},
    /* Nebula: violet dust, rose gas and a blue glow */
    {8, 0, {{6, 0, 18}, {64, 10, 92}, {170, 40, 150}, {250, 118, 140}, {255, 220, 196}, {120, 196, 232}, {42, 62, 160}, {16, 6, 54}}},
    /* Ocean: the deep, the shallows and the foam */
    {8, 0, {{0, 10, 26}, {0, 50, 92}, {0, 118, 142}, {38, 188, 170}, {206, 246, 224}, {60, 168, 190}, {10, 80, 130}, {0, 26, 62}}},
    /* Gold: old bronze to bright gold */
    {8, 0, {{22, 10, 0}, {92, 50, 6}, {190, 130, 30}, {250, 214, 110}, {255, 250, 222}, {222, 170, 60}, {132, 80, 16}, {52, 26, 0}}},
    /* Forest: moss, leaves and sunlit grass */
    {8, 0, {{4, 16, 6}, {20, 60, 22}, {60, 120, 32}, {150, 182, 62}, {232, 232, 150}, {110, 160, 62}, {40, 92, 42}, {10, 40, 22}}},
    /* Sunset: dusk violet, rose, orange and a last gold */
    {8, 0, {{22, 6, 44}, {92, 20, 92}, {200, 50, 90}, {250, 120, 60}, {255, 212, 104}, {250, 150, 90}, {170, 60, 110}, {62, 16, 72}}},
    /* Magma */
    {9, 1, {{0, 0, 4}, {28, 16, 68}, {79, 18, 123}, {129, 37, 129}, {181, 54, 122}, {229, 80, 100}, {251, 135, 97}, {254, 194, 135}, {252, 253, 191}}},
    /* Viridis */
    {10, 1, {{68, 1, 84}, {72, 40, 120}, {62, 74, 137}, {49, 104, 142}, {38, 130, 142}, {31, 158, 137}, {53, 183, 121}, {109, 205, 89}, {180, 222, 44}, {253, 231, 37}}},
};

int
palette_bykey (const char *key)
{
    int i;
    for (i = 0; i < NPALETTES; i++)
        if (!strcmp (key, palettekeys[i]))
            return i;
    return -1;
}

/* The colour at t (0 to 1, one trip round the loop) of named palette n,
 * a Catmull-Rom spline through the stops, so the gradient has no corners. */
void
palettecolor (int n, double t, int *r, int *g, int *b)
{
    const struct namedpalette *p;
    int len, i, k, c[3];
    int idx[4];
    double f;
    if (n < 0 || n >= NPALETTES)
        n = 0;
    p = namedpalettes + n;
    len = p->mirror ? 2 * (p->nstops - 1) : p->nstops;
    t -= floor (t);
    f = t * len;
    i = (int) f;
    f -= i;
    for (k = 0; k < 4; k++) {
        int j = ((i - 1 + k) % len + len) % len;
        if (p->mirror && j >= p->nstops)
            j = len - j;
        idx[k] = j;
    }
    for (k = 0; k < 3; k++) {
        double p0 = p->stops[idx[0]][k], p1 = p->stops[idx[1]][k];
        double p2 = p->stops[idx[2]][k], p3 = p->stops[idx[3]][k];
        double v = 0.5 * ((2 * p1) + (-p0 + p2) * f + (2 * p0 - 5 * p1 + 4 * p2 - p3) * f * f + (-p0 + 3 * p1 - 3 * p2 + p3) * f * f * f);
        c[k] = v < 0 ? 0 : v > 255 ? 255 : (int) (v + 0.5);
    }
    *r = c[0];
    *g = c[1];
    *b = c[2];
}
