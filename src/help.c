/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * The help: help/calm.hlp, compiled in as helptext (src/help.inc, made by
 * asciiverse/build.sh), in XaoS's format: pages start with a line
 * "%name", their text is xshl markup (xshl.c). help_make () is XaoS's
 * (src/util/help.c), reading the text from memory instead of a file.
 *
 * Copyright (C) 1996 Jan Hubicka, Thomas Marsh and the XaoS contributors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "calm.h"
#include "xshl.h"

const char helptext[] =
#include "help.inc"
    ;

struct helpstatus
{
    int eol;
    const char *p;
};

static int
hgetc (struct helpstatus *s)
{
    return *s->p ? (unsigned char) *s->p++ : -1;
}

static int
gethelp (void *userdata)
{
    struct helpstatus *s = (struct helpstatus *) userdata;
    int c = hgetc (s);
    if (c == '\r')
        return gethelp (userdata);
    if (c < 0 || c > 255)
        return 0;
    if (c == '%' && s->eol)
        return 0;
    s->eol = (c == '\n');
    return c;
}

struct xshl_line *
help_make (const char *command, int getwidth (void *, int flags, const char *text), int width, int smallheight, int bigheight)
{
    struct helpstatus s;
    s.p = helptext;
    s.eol = 1;
    while (*s.p) {
        int c = hgetc (&s);
        if (c == '%' && s.eol) {
            size_t n = strlen (command);
            if (!strncmp (s.p, command, n) && (isspace ((unsigned char) s.p[n]) || !s.p[n])) {
                s.p += n;
                while (*s.p && *s.p != '\n')
                    s.p++;
                if (*s.p)
                    s.p++;
                s.eol = 1;
                return xshl_interpret (&s, gethelp, width, getwidth, 0, smallheight, bigheight);
            }
        }
        s.eol = (c == '\n');
    }
    return NULL;
}
