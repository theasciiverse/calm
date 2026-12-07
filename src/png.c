/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * PNG images, written with zlib: 8-bit RGB, one filter per row.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "calm.h"

static void
be32 (unsigned char *b, unsigned long v)
{
    b[0] = v >> 24, b[1] = v >> 16, b[2] = v >> 8, b[3] = v;
}

static int
chunk (FILE *f, const char *type, const unsigned char *data, unsigned long len)
{
    unsigned char b[4];
    unsigned long crc = crc32 (0, (const unsigned char *) type, 4);
    if (len)
        crc = crc32 (crc, data, len);
    be32 (b, len);
    fwrite (b, 1, 4, f);
    fwrite (type, 1, 4, f);
    if (len)
        fwrite (data, 1, len, f);
    be32 (b, crc);
    return fwrite (b, 1, 4, f) == 4;
}

int
png_write (const char *path, const unsigned char *rgba, int w, int h)
{
    static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    unsigned char hdr[13];
    size_t rowlen = (size_t) w * 3 + 1, rawlen = rowlen * h;
    unsigned char *raw = malloc (rawlen), *z;
    uLongf zlen = compressBound (rawlen);
    FILE *f;
    int x, y, ok;
    if (!raw)
        return 0;
    /* each row with the "Sub" filter: neighbours in a picture
       are alike, so the differences pack well */
    for (y = 0; y < h; y++) {
        unsigned char *o = raw + y * rowlen;
        const unsigned char *in = rgba + (size_t) y * w * 4;
        o[0] = 1;
        for (x = 0; x < w; x++) {
            int c;
            for (c = 0; c < 3; c++)
                o[1 + x * 3 + c] = in[x * 4 + c] - (x ? in[(x - 1) * 4 + c] : 0);
        }
    }
    z = malloc (zlen);
    if (!z || compress2 (z, &zlen, raw, rawlen, 6) != Z_OK) {
        free (raw);
        free (z);
        return 0;
    }
    free (raw);
    f = fopen (path, "wb");
    if (!f) {
        free (z);
        return 0;
    }
    be32 (hdr, w);
    be32 (hdr + 4, h);
    hdr[8] = 8;                 /* bits per channel */
    hdr[9] = 2;                 /* RGB */
    hdr[10] = hdr[11] = hdr[12] = 0;
    fwrite (sig, 1, 8, f);
    chunk (f, "IHDR", hdr, 13);
    chunk (f, "IDAT", z, zlen);
    ok = chunk (f, "IEND", NULL, 0);
    free (z);
    return fclose (f) == 0 && ok;
}
