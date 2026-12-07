/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * Places: a spot in a fractal, saved as a small file of commands in the
 * manner of XaoS's position files, one command per line in parentheses,
 * comments after a semicolon:
 *
 *   ; The Heart of the Bulb
 *   (fractal 'mandelbulb)
 *   (power 8)
 *   (camera 0.0 0.55 2.55)
 *   (look 0 -12)                 ; yaw and pitch, degrees, or
 *   (lookat 0 0 0)               ; a point to look at
 *   (fov 55)
 *   (namedpalette 'ember 0)
 *   (torch 1)                    ; the explorer's torch, on
 *   (text "The Heart of the Bulb")
 *
 * The places in Places are compiled in from places/; the ones you save go
 * to a folder of your own and show up under Places, Your places.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif
#include "calm.h"

struct builtin
{
    const char *file, *text;
};
static const struct builtin builtins[] = {
#include "places.inc"
};
#define NBUILTINS ((int) (sizeof (builtins) / sizeof (*builtins)))

struct place *places;
int nplaces;
int nbuiltinplaces;

char *
readfile (const char *path)
{
    FILE *f = fopen (path, "rb");
    long n;
    char *b;
    if (!f)
        return NULL;
    fseek (f, 0, SEEK_END);
    n = ftell (f);
    fseek (f, 0, SEEK_SET);
    if (n < 0 || n > 1 << 20 || !(b = malloc (n + 1))) {
        fclose (f);
        return NULL;
    }
    n = fread (b, 1, n, f);
    b[n] = 0;
    fclose (f);
    return b;
}

/* ---- reading ------------------------------------------------------------- */

#define MAXARGS 8
struct cmd
{
    char name[32];
    int n;
    char arg[MAXARGS][128];
};

static const char *
skip (const char *p)
{
    for (;;) {
        while (*p && isspace ((unsigned char) *p))
            p++;
        if (*p != ';')
            return p;
        while (*p && *p != '\n')
            p++;
    }
}

/* the next command, or NULL at the end */
static const char *
nextcmd (const char *p, struct cmd *c)
{
    int k;
    memset (c, 0, sizeof (*c));
    p = skip (p);
    while (*p && *p != '(')
        p = skip (p + 1);
    if (!*p)
        return NULL;
    p = skip (p + 1);
    for (k = 0; *p && !isspace ((unsigned char) *p) && *p != ')' && k < 31; p++)
        c->name[k++] = *p;
    for (;;) {
        p = skip (p);
        if (!*p)
            return p;
        if (*p == ')')
            return p + 1;
        k = 0;
        if (*p == '"') {
            for (p++; *p && *p != '"'; p++)
                if (k < 127 && c->n < MAXARGS)
                    c->arg[c->n][k++] = *p;
            if (*p)
                p++;
        } else {
            if (*p == '\'')
                p++;
            for (; *p && !isspace ((unsigned char) *p) && *p != ')'; p++)
                if (k < 127 && c->n < MAXARGS)
                    c->arg[c->n][k++] = *p;
        }
        if (c->n < MAXARGS)
            c->n++;
    }
}

static double
num (const struct cmd *c, int i)
{
    return i < c->n ? strtod (c->arg[i], NULL) : 0;
}

int
place_parse (const char *text, struct scene *s, char *name, int namesize)
{
    struct cmd c;
    const char *p = text;
    int fractal = -1, known = 0;
    double yaw = 0, pitch = 0, lookat[3] = { 0, 0, 0 };
    int look = 0;
    /* the fractal first, as it sets everything else to its defaults */
    while ((p = nextcmd (p, &c)) != NULL)
        if (!strcmp (c.name, "fractal") && c.n >= 1)
            fractal = fractal_bykey (c.arg[0]);
    if (fractal < 0)
        return 0;
    scene_home (s, fractal);
    if (name && namesize)
        name[0] = 0;
    for (p = text; (p = nextcmd (p, &c)) != NULL;) {
        known++;
        if (!strcmp (c.name, "camera") && c.n >= 3) {
            s->pos[0] = num (&c, 0);
            s->pos[1] = num (&c, 1);
            s->pos[2] = num (&c, 2);
        } else if (!strcmp (c.name, "look") && c.n >= 2) {
            yaw = num (&c, 0);
            pitch = num (&c, 1);
            look = 1;
        } else if (!strcmp (c.name, "lookat") && c.n >= 3) {
            /* yaw and pitch that look at a point, worked out once the
               camera is known, below */
            lookat[0] = num (&c, 0);
            lookat[1] = num (&c, 1);
            lookat[2] = num (&c, 2);
            look = 2;
        } else if (!strcmp (c.name, "fov") && c.n >= 1) {
            s->fov = num (&c, 0);
            if (s->fov < 5)
                s->fov = 5;
            if (s->fov > 140)
                s->fov = 140;
        } else if (!strcmp (c.name, "power"))
            s->power = num (&c, 0);
        else if (!strcmp (c.name, "scale"))
            s->scale = num (&c, 0);
        else if (!strcmp (c.name, "twist"))
            s->angle = num (&c, 0);
        else if (!strcmp (c.name, "julia") && c.n >= 4) {
            int i;
            for (i = 0; i < 4; i++)
                s->julia[i] = num (&c, i);
        } else if (!strcmp (c.name, "namedpalette") && c.n >= 1) {
            int k = palette_bykey (c.arg[0]);
            if (k >= 0)
                s->palette = k;
            s->palshift = num (&c, 1);
        } else if (!strcmp (c.name, "torch") || !strcmp (c.name, "lantern"))
            s->torch = c.n >= 1 ? num (&c, 0) != 0 : 1;       /* lantern: 0.1.4 */
        else if (!strcmp (c.name, "text") && c.n >= 1 && name)
            snprintf (name, namesize, "%s", c.arg[0]);
    }
    if (look == 1) {
        s->yaw = yaw * M_PI / 180;
        s->pitch = pitch * M_PI / 180;
    } else if (look == 2) {
        double d[3], l;
        int i;
        for (i = 0; i < 3; i++)
            d[i] = lookat[i] - s->pos[i];
        l = sqrt (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l > 0) {
            s->yaw = atan2 (-d[0], -d[2]);
            s->pitch = asin (d[1] / l);
        }
    }
    return known > 0;
}

/* ---- writing --------------------------------------------------------------- */

int
place_write (const char *path, const struct scene *s, const char *name)
{
    FILE *f = fopen (path, "w");
    const char *q;
    if (!f)
        return 0;
    fprintf (f, "; %s\n;\n; A place in Calm, saved by Calm %s. Open it with File, Open place,\n", name && *name ? name : "A place", CALM_VERSION);
    fprintf (f, "; or start Calm with it: calm -place %s\n", path);
    fprintf (f, "(fractal '%s)\n", fractals[s->fractal].key);
    switch (s->fractal) {
        case F_BULB:
            fprintf (f, "(power %.6g)\n", s->power);
            break;
        case F_BOX:
        case F_SIERPINSKI:
            fprintf (f, "(scale %.6g)\n", s->scale);
            break;
        case F_JULIA:
            fprintf (f, "(julia %.6g %.6g %.6g %.6g)\n", s->julia[0], s->julia[1], s->julia[2], s->julia[3]);
            break;
        case F_KALEIDO:
            fprintf (f, "(twist %.6g)\n", s->angle);
            break;
    }
    fprintf (f, "(camera %.12g %.12g %.12g)\n", s->pos[0], s->pos[1], s->pos[2]);
    fprintf (f, "(look %.8g %.8g)\n", s->yaw * 180 / M_PI, s->pitch * 180 / M_PI);
    fprintf (f, "(fov %.6g)\n", s->fov);
    fprintf (f, "(namedpalette '%s %.6g)\n", palettekeys[s->palette], s->palshift);
    if (s->torch)
        fputs ("(torch 1)\n", f);
    if (name && *name) {
        fputs ("(text \"", f);
        for (q = name; *q; q++)
            if (*q != '"')
                fputc (*q, f);
        fputs ("\")\n", f);
    }
    return fclose (f) == 0;
}

/* a place is called by its file name, with or without .cpl and the
   number that puts it in order in Places: 10-heart.cpl, 10-heart, heart */
int
place_is (const struct place *p, const char *what)
{
    const char *f = p->file;
    size_t l;
    int k;
    for (k = 0; k < 2; k++) {
        l = strlen (what);
        if (!strcmp (f, what) || (!strncmp (f, what, l) && !strcmp (f + l, ".cpl")))
            return 1;
        /* again without the number */
        while (*f >= '0' && *f <= '9')
            f++;
        if (*f != '-' || f == p->file)
            return 0;
        f++;
    }
    return 0;
}

/* ---- the list in Places ------------------------------------------------------ */

static void
add (const char *file, const char *text)
{
    struct place p;
    memset (&p, 0, sizeof (p));
    if (!place_parse (text, &p.scene, p.name, sizeof (p.name)))
        return;
    snprintf (p.file, sizeof (p.file), "%s", file);
    if (!p.name[0]) {
        char *dot;
        snprintf (p.name, sizeof (p.name), "%s", file);
        if ((dot = strrchr (p.name, '.')))
            *dot = 0;
    }
    places = realloc (places, (nplaces + 1) * sizeof (*places));
    places[nplaces++] = p;
}

static int
bynamecmp (const void *a, const void *b)
{
    return strcmp (*(char *const *) a, *(char *const *) b);
}

/* the folder your own places go to; NULL if there is no home */
const char *
place_userdir (int make)
{
    static char dir[1024];
    const char *base;
#ifdef _WIN32
    base = getenv ("APPDATA");
    if (!base)
        return NULL;
    snprintf (dir, sizeof (dir), "%s\\calm\\places", base);
    if (make) {
        char d[1024];
        snprintf (d, sizeof (d), "%s\\calm", base);
        mkdir (d);
        mkdir (dir);
    }
#else
    base = getenv ("XDG_DATA_HOME");
    if (base && *base)
        snprintf (dir, sizeof (dir), "%s/calm/places", base);
    else if ((base = getenv ("HOME")))
        snprintf (dir, sizeof (dir), "%s/.local/share/calm/places", base);
    else
        return NULL;
    if (make) {
        /* mkdir -p */
        char d[1024], *s;
        snprintf (d, sizeof (d), "%s", dir);
        for (s = d + 1; *s; s++)
            if (*s == '/') {
                *s = 0;
                mkdir (d, 0755);
                *s = '/';
            }
        mkdir (d, 0755);
    }
#endif
    return dir;
}

void
places_load (void)
{
    int i;
    const char *dir;
    DIR *d;
    free (places);
    places = NULL;
    nplaces = 0;
    for (i = 0; i < NBUILTINS; i++)
        add (builtins[i].file, builtins[i].text);
    nbuiltinplaces = nplaces;
    if ((dir = place_userdir (0)) && (d = opendir (dir))) {
        struct dirent *e;
        char *names[512];
        int n = 0;
        while ((e = readdir (d)) && n < 512) {
            size_t l = strlen (e->d_name);
            if (l > 4 && !strcmp (e->d_name + l - 4, ".cpl"))
                names[n++] = strdup (e->d_name);
        }
        closedir (d);
        qsort (names, n, sizeof (*names), bynamecmp);
        for (i = 0; i < n; i++) {
            char path[2048], *text;
            snprintf (path, sizeof (path), "%s/%s", dir, names[i]);
            if ((text = readfile (path))) {
                add (names[i], text);
                free (text);
            }
            free (names[i]);
        }
    }
}
