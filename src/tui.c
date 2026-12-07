/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * The explorer: the picture through Notcurses, flying, the menus, places
 * and the tour.
 *
 * The terminal side is XaoS's Notcurses driver (src/ui/ui-drv/nc/ui_nc.c
 * in the Asciiverse XaoS), cut down to what Calm needs: the picture on a
 * plane in whichever blitter View, Renderer picks (Kitty or Sixel pixels,
 * octants, sextants, quadrants, half blocks, braille or ASCII), text over
 * it on a plane of its own, drawn on the picture darkened so it reads
 * over anything, and the menus, dialogs and help (gui.c) on top.
 *
 * Rendering is progressive: while you fly, frames come at a lower
 * resolution, chosen to keep about 25 a second, without shadows or
 * occlusion; once you stop, the picture is drawn again at full resolution,
 * then with shadows and occlusion, then sample by sample, jittered within
 * each pixel, for smooth edges. The render threads work in the background
 * (render.c) while this thread reads the terminal, and a frame still being
 * refined is dropped as soon as you move.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */
#include <ctype.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <notcurses/notcurses.h>
#include "calm.h"
#include "menu.h"
#include "gui.h"
#include "tui.h"

#ifndef _WIN32
/* from ncurses' term.h, which is not included for its many macros */
struct term;
extern struct term *cur_term;
extern int setupterm (const char *, int, int *);
extern int del_curterm (struct term *);
#endif

static struct notcurses *nc;
static struct ncplane *stdp, *imgplane, *textplane, *guiplane;
static unsigned cols, rows;     /* terminal size in cells */
static unsigned top;            /* rows above the picture: the menu bar */
static unsigned imgrows;        /* rows the picture covers */
static unsigned cpixw, cpixh;   /* pixels of one cell, as the terminal reports them */
static int cellw = 1, cellh = 2;        /* picture pixels per cell */
static ncblitter_e blitter;
static int multiplexer;         /* inside tmux or GNU screen */
static int imgw, imgh;          /* the picture, in pixels */
static double aspect = 1;       /* a picture pixel's width over its height */
static unsigned char *shown;    /* the picture as last finished, RGBA */
static unsigned char *visual;   /* what notcurses gets: shown, faded */
static unsigned char *small;    /* a lower-resolution frame before scaling */
static float *accum;
static int quit;

/* ---- the scene, and what is going on --------------------------------------- */

static struct scene cur;        /* where you are */
static char curname[96];        /* the place you are at, if any */
#define UNDOS 64
static struct scene undos[UNDOS], redos[UNDOS];
static int nundo, nredo;

static double vf, vr, vu, vyaw, vpitch; /* flying: speeds along forward,
                                           right and up (in distances to
                                           the surface per second), turning */
static double speedmul = 1;     /* Calculation, Flying speed */
static double target;           /* where [ and ] morph to */
static int morphing;
static int buttons;             /* mouse buttons held, that are ours */
static int dragx, dragy;        /* the pointer at the last drag, picture pixels */
static int orbitmode;           /* View, Orbit (o): the left button orbits */
static int orbiting;            /* this drag orbits round pivot */
static double pivot[3];
static int mousex, mousey;
static int resting = 1;         /* nothing moved since the last undo point */

static int hud;                 /* View, Coordinates */
static int aa = 1;              /* Calculation, Anti-aliasing */
static int detail = 1;          /* Fast, Balanced, Fine */

static char msg[160];
static double msg_until;
static char title[96];
static double title_until;
static int textdirty;           /* the text over the picture must be drawn again */

/* the tour, and flying to a place */
enum
{ T_OFF, T_GLIDE, T_FADEOUT, T_FADEIN, T_HOLD };
static int touring;             /* the tour plays */
static int tphase = T_OFF;
static double tclock, tlen;     /* time in this phase, and its length */
static int tplace;              /* the place flown to */
static struct scene tfrom;
static double fade = 1;         /* the picture's brightness, for fades */

/* ---- render passes ------------------------------------------------------------ */

enum
{ P_NONE, P_MOVING, P_PREVIEW, P_STILL };
static struct job job;
static int running;             /* a job is on the threads */
static int pass;                /* the pass it is, or the last one was */
static int samples;             /* still samples in accum */
static int framed;              /* the picture shows the scene in job.scene */
static double scale = 2;        /* while moving: picture pixels per rendered one */
static double jobstart;
static int redraw;              /* the picture must be drawn again */
static double lastframe;        /* when the last moving frame was shown */
static int rich;                /* moving frames are quick enough at full
                                   resolution to have shadows and occlusion */

static double
now (void)
{
    struct timespec ts;
    clock_gettime (CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

void
uih_message (struct uih_context *c, const char *s)
{
    (void) c;
    snprintf (msg, sizeof (msg), "%s", s);
    msg_until = now () + 2.6;
    textdirty = 1;
}

static void
message (const char *fmt, double v)
{
    char s[160];
    snprintf (s, sizeof (s), fmt, v);
    uih_message (NULL, s);
}

static void
undo_point (void)
{
    if (nundo == UNDOS) {
        memmove (undos, undos + 1, sizeof (undos[0]) * (UNDOS - 1));
        nundo--;
    }
    undos[nundo++] = cur;
    nredo = 0;
}

static void
stop_moving (void)
{
    vf = vr = vu = vyaw = vpitch = 0;
    morphing = 0;
}

static void
tour_stop (void)
{
    touring = 0;
    tphase = T_OFF;
    fade = 1;
    redraw = 1;
}

/* ---- the blitters (View, Renderer), as XaoS has them ------------------------ */

static const char *const blitnames[] = {
    "Best available",
    "Pixels (Kitty or Sixel graphics)",
    "Octants, finest blocks",
    "Sextants, six blocks per cell",
    "Quadrants, four blocks per cell",
    "Half blocks, two per cell",
    "Braille dots, one colour per cell",
    "ASCII characters",
};
static const char *const blitsay[] = {
    "best available", "pixels", "octants", "sextants", "quadrants", "half blocks",
    "braille dots", "ASCII characters",
};
static const char *const blitshort[] = {
    "auto", "pixel", "octant", "sextant", "quadrant", "half", "braille", "ascii",
};
static const ncblitter_e blitters[] = {
    NCBLIT_DEFAULT, NCBLIT_PIXEL, NCBLIT_4x2, NCBLIT_3x2, NCBLIT_2x2, NCBLIT_2x1,
    NCBLIT_BRAILLE, NCBLIT_1x1,
};
#define NBLITTERS ((int) (sizeof (blitters) / sizeof (*blitters)))
static int blitchoice;
static char bestname[64] = "Best available";
static int blitmsg;             /* say which it is once it draws */

static int
blitindex (ncblitter_e b)
{
    int i;
    for (i = 1; i < NBLITTERS; i++)
        if (blitters[i] == b)
            return i;
    return 0;
}

/* the largest picture a pixel blitter gets; bigger terminals get it scaled */
#define MAXPIXELW 1280
#define MAXPIXELH 800

static ncblitter_e
best_blitter (void)
{
    if (!multiplexer && notcurses_check_pixel_support (nc) > NCPIXEL_NONE)
        return NCBLIT_PIXEL;
    if (notcurses_canoctant (nc))
        return NCBLIT_4x2;
    if (notcurses_cansextant (nc))
        return NCBLIT_3x2;
    if (notcurses_canquadrant (nc))
        return NCBLIT_2x2;
    if (notcurses_canhalfblock (nc))
        return NCBLIT_2x1;
    return NCBLIT_1x1;
}

/* the blitter to use and its cell geometry, in picture pixels; notcurses
   falls back to a lesser blitter when the terminal lacks the asked one */
static void
choose_geometry (void)
{
    struct ncvisual_options vo;
    ncvgeom geom;
    unsigned scaley = 2, scalex = 1;
    ncblitter_e b = blitters[blitchoice];
    if (b == NCBLIT_DEFAULT)
        b = best_blitter ();
    memset (&vo, 0, sizeof (vo));
    memset (&geom, 0, sizeof (geom));
    vo.n = imgplane;
    vo.blitter = b;
    vo.scaling = NCSCALE_STRETCH;
    if (!ncvisual_geom (nc, NULL, &vo, &geom) && geom.scalex && geom.scaley) {
        b = geom.blitter;
        scalex = geom.scalex;
        scaley = geom.scaley;
    } else
        b = NCBLIT_2x1;
    blitter = b;
    imgrows = rows - top;
    if (b == NCBLIT_PIXEL) {
        int f = 1;
        /* Sixel, and Kitty graphics without its don't-move-the-cursor
           key, scroll the screen when an image reaches the bottom row, so
           notcurses keeps them out of it */
        if (geom.maxpixely && scaley && geom.maxpixely < rows * scaley && geom.maxpixely / scaley > top)
            imgrows = geom.maxpixely / scaley - top;
        if (imgrows > rows - top)
            imgrows = rows - top;
        while ((int) (cols * scalex) / f > MAXPIXELW || (int) (imgrows * scaley) / f > MAXPIXELH)
            f++;
        scalex = scalex / f > 0 ? scalex / f : 1;
        scaley = scaley / f > 0 ? scaley / f : 1;
    }
    snprintf (bestname, sizeof (bestname), "%s: %s", blitnames[0], blitsay[blitindex (blitchoice ? best_blitter () : b)]);
    cellw = scalex;
    cellh = scaley;
    if (cpixw && cpixh)
        aspect = ((double) cpixw / cellw) / ((double) cpixh / cellh);
    else
        aspect = cellh / (2.0 * cellw);
    if (b == NCBLIT_PIXEL)
        aspect = 1;
}

/* the planes: the picture below the menu bar, text above it, the menus
   and dialogs on top, over the whole terminal. Made anew when the blitter
   changes, as a plane that held a Sixel or Kitty image does not go back
   to cells cleanly. */
static void
make_planes (void)
{
    struct ncplane_options po;
    uint64_t channels = 0;
    if (guiplane)
        ncplane_destroy (guiplane);
    if (textplane)
        ncplane_destroy (textplane);
    if (imgplane)
        ncplane_destroy (imgplane);
    memset (&po, 0, sizeof (po));
    po.y = top;
    po.rows = rows - top;
    po.cols = cols;
    imgplane = ncplane_create (stdp, &po);
    textplane = ncplane_create (stdp, &po);
    po.y = 0;
    po.rows = rows;
    guiplane = ncplane_create (stdp, &po);
    ncchannels_set_fg_alpha (&channels, NCALPHA_TRANSPARENT);
    ncchannels_set_bg_alpha (&channels, NCALPHA_TRANSPARENT);
    ncplane_set_base (textplane, "", 0, channels);
    ncplane_set_base (guiplane, "", 0, channels);
    ncgui_setplane (guiplane, rows, cols);
}

static void
setup_screen (void)
{
    if (running) {
        render_abort ();
        running = 0;
    }
    notcurses_refresh (nc, &rows, &cols);
    ncplane_pixel_geom (stdp, NULL, NULL, &cpixh, &cpixw, NULL, NULL);
    if (!cols)
        cols = 1;
    if (!rows)
        rows = 1;
    top = ncgui_barrows () && rows > 3 ? 1 : 0;
    make_planes ();
    choose_geometry ();
    imgw = cols * cellw;
    imgh = imgrows * cellh;
    if (imgw < 1)
        imgw = 1;
    if (imgh < 1)
        imgh = 1;
    free (shown);
    free (visual);
    free (small);
    free (accum);
    shown = calloc ((size_t) imgw * imgh, 4);
    visual = calloc ((size_t) imgw * imgh, 4);
    small = calloc ((size_t) imgw * imgh, 4);
    accum = calloc ((size_t) imgw * imgh * 3, sizeof (float));
    if (!shown || !visual || !small || !accum) {
        notcurses_stop (nc);
        fprintf (stderr, "calm: not enough memory for a %dx%d picture\n", imgw, imgh);
        exit (1);
    }
    framed = 0;
    pass = P_NONE;
    redraw = 1;
    ncgui_refresh ();
}

/* ---- the picture ------------------------------------------------------------------ */

void
nc_picture_rgb (int col, int row, unsigned *r, unsigned *g, unsigned *b)
{
    unsigned long sr = 0, sg = 0, sb = 0, n = (unsigned long) cellw * cellh;
    int px, py, y = row - (int) top;
    if (!shown || col < 0 || y < 0 || col >= (int) cols || y >= (int) imgrows) {
        *r = *g = *b = 0;
        return;
    }
    for (py = y * cellh; py < (y + 1) * cellh; py++) {
        const unsigned char *line = shown + ((size_t) py * imgw + (size_t) col * cellw) * 4;
        for (px = 0; px < cellw; px++, line += 4)
            sr += line[0], sg += line[1], sb += line[2];
    }
    *r = sr * fade / n;
    *g = sg * fade / n;
    *b = sb * fade / n;
}

int
nc_picture_pixels (void)
{
    return blitter == NCBLIT_PIXEL;
}

/* text over the picture: bright, on the picture under it darkened */
static void
say (int row, int col, const char *s, int bold)
{
    int len, i;
    if (row < 0 || row >= (int) imgrows)
        return;
    for (len = 0, i = 0; s[i]; i++)
        if ((s[i] & 0xc0) != 0x80)
            len++;
    if (col < 0)
        col = len < (int) cols ? ((int) cols - len) / 2 : 0;
    for (i = 0; *s && col + i < (int) cols; i++) {
        unsigned r, g, b;
        int n = 1;
        char egc[8];
        while ((s[n] & 0xc0) == 0x80)
            n++;
        memcpy (egc, s, n);
        egc[n] = 0;
        s += n;
        if (col + i < 0)
            continue;
        nc_picture_rgb (col + i, row + top, &r, &g, &b);
        ncplane_set_bg_rgb8 (textplane, r / 4, g / 4, b / 4);
        ncplane_set_fg_rgb8 (textplane, 246, 246, 246);
        ncplane_set_styles (textplane, bold ? NCSTYLE_BOLD : NCSTYLE_NONE);
        ncplane_putegc_yx (textplane, row, col + i, egc, NULL);
    }
}

static void
hud_line (char *s, size_t size)
{
    double d = render_distance (&cur, cur.pos);
    char par[48] = "";
    switch (cur.fractal) {
        case F_BULB:
            snprintf (par, sizeof (par), "  power %.2f", cur.power);
            break;
        case F_BOX:
        case F_SIERPINSKI:
            snprintf (par, sizeof (par), "  scale %.3f", cur.scale);
            break;
        case F_JULIA:
            snprintf (par, sizeof (par), "  c %+.3f %+.3fi %+.3fj %+.3fk", cur.julia[0], cur.julia[1], cur.julia[2], cur.julia[3]);
            break;
        case F_KALEIDO:
            snprintf (par, sizeof (par), "  twist %.1f", cur.angle);
            break;
    }
    snprintf (s, size, " %s%s  at %+.6f %+.6f %+.6f  looking %.0f %+.0f  surface %.3g ",
              fractals[cur.fractal].name, par, cur.pos[0], cur.pos[1], cur.pos[2],
              fmod (cur.yaw * 180 / M_PI + 360000, 360), cur.pitch * 180 / M_PI, d);
}

static void
draw_text (void)
{
    double t = now ();
    ncplane_erase (textplane);
    if (hud) {
        char s[256];
        hud_line (s, sizeof (s));
        say (0, 0, s, 0);
    }
    if (title_until > t && title[0])
        say (imgrows - 3, -1, title, 1);
    if (msg_until > t && msg[0])
        say (imgrows - 1 - (top ? 0 : 0), -1, msg, 0);
}

static void
display (void)
{
    struct ncvisual *v;
    struct ncvisual_options vo;
    size_t i, n = (size_t) imgw * imgh * 4;
    if (fade < 1) {
        int f = (int) (fade * 256);
        for (i = 0; i < n; i += 4) {
            visual[i] = shown[i] * f >> 8;
            visual[i + 1] = shown[i + 1] * f >> 8;
            visual[i + 2] = shown[i + 2] * f >> 8;
            visual[i + 3] = 255;
        }
    } else
        memcpy (visual, shown, n);
    v = ncvisual_from_rgba (visual, imgh, imgw * 4, imgw);
    if (v) {
        memset (&vo, 0, sizeof (vo));
        vo.n = imgplane;
        vo.blitter = blitter;
        vo.scaling = NCSCALE_STRETCH;
        ncvisual_blit (nc, v, &vo);
        ncvisual_destroy (v);
    }
    draw_text ();
    /* the menus' shadows show the picture under them */
    if (ncgui_visible ())
        ncgui_draw (1);
    notcurses_render (nc);
    if (blitmsg) {
        blitmsg = 0;
        {
            char s[128];
            int got = blitindex (blitter);
            if (!blitchoice)
                snprintf (s, sizeof (s), "Renderer: best available, %s", blitsay[got]);
            else if (got != blitchoice)
                snprintf (s, sizeof (s), "%c%s not supported here: using %s", blitnames[blitchoice][0], blitsay[blitchoice] + 1, blitsay[got]);
            else
                snprintf (s, sizeof (s), "Renderer: %s", blitsay[got]);
            uih_message (NULL, s);
            draw_text ();
            notcurses_render (nc);
        }
    }
}

/* a smaller frame, scaled up to the picture, bilinear */
static void
scale_up (const unsigned char *in, int w, int h)
{
    int x, y;
    for (y = 0; y < imgh; y++) {
        float fy = (y + 0.5f) * h / imgh - 0.5f;
        int y0 = fy < 0 ? 0 : (int) fy, y1 = y0 + 1 < h ? y0 + 1 : h - 1;
        float wy = fy - y0;
        unsigned char *o = shown + (size_t) y * imgw * 4;
        if (wy < 0)
            wy = 0;
        for (x = 0; x < imgw; x++, o += 4) {
            float fx = (x + 0.5f) * w / imgw - 0.5f;
            int x0 = fx < 0 ? 0 : (int) fx, x1 = x0 + 1 < w ? x0 + 1 : w - 1, c;
            float wx = fx - x0;
            const unsigned char *a = in + ((size_t) y0 * w + x0) * 4, *b = in + ((size_t) y0 * w + x1) * 4;
            const unsigned char *cc = in + ((size_t) y1 * w + x0) * 4, *d = in + ((size_t) y1 * w + x1) * 4;
            if (wx < 0)
                wx = 0;
            for (c = 0; c < 3; c++) {
                float top_ = a[c] + (b[c] - a[c]) * wx, bot = cc[c] + (d[c] - cc[c]) * wx;
                o[c] = (unsigned char) (top_ + (bot - top_) * wy + 0.5f);
            }
            o[3] = 255;
        }
    }
}

static int
maxsamples (void)
{
    if (!aa)
        return 1;
    return blitter == NCBLIT_PIXEL ? 6 : 10;
}

static void
apply_detail (void)
{
    static const int steps[3] = { 140, 260, 420 };
    static const float det[3] = { 1.2f, 0.75f, 0.45f };
    quality_still.steps = steps[detail];
    quality_still.detail = det[detail];
    quality_moving.steps = detail == 2 ? 120 : 90;
}

static void
start_job (int p)
{
    job.scene = cur;
    job.aspect = aspect;
    job.accum = accum;
    job.sample = 0;
    pass = p;
    if (p == P_MOVING) {
        job.q = rich && scale <= 1.001 ? quality_still : quality_moving;
        job.w = (int) (imgw / scale + 0.5);
        job.h = (int) (imgh / scale + 0.5);
    } else if (p == P_PREVIEW) {
        job.q = quality_moving;
        job.w = imgw;
        job.h = imgh;
    } else {
        job.q = quality_still;
        job.w = imgw;
        job.h = imgh;
        job.sample = samples;
    }
    if (job.w < 1)
        job.w = 1;
    if (job.h < 1)
        job.h = 1;
    jobstart = now ();
    render_start (&job);
    running = 1;
}

/* a job is done: show it */
static void
finish_job (void)
{
    double took = now () - jobstart;
    running = 0;
    if (pass == P_STILL) {
        samples++;
        render_develop (accum, samples, imgw, imgh, shown, imgw * 4);
    } else {
        render_develop (accum, 1, job.w, job.h, small, job.w * 4);
        if (job.w == imgw && job.h == imgh)
            memcpy (shown, small, (size_t) imgw * imgh * 4);
        else
            scale_up (small, job.w, job.h);
        if (pass == P_PREVIEW)
            samples = 0;
    }
    if (pass == P_MOVING) {
        /* keep frames coming at about 25 a second: the next one is as big
           as fits in that time, judged from this one */
        double want = 0.038, f = sqrt (took / want);
        if (f < 0.7)
            f = 0.7;
        if (f > 1.6)
            f = 1.6;
        if (job.q.shadows) {
            /* a rich frame that took too long: plain ones from now on */
            if (took > 0.04)
                rich = 0;
        } else if (scale <= 1.001 && took < 0.01)
            rich = 1;
        else
            scale *= 0.5 + 0.5 * f;
        if (scale < 1)
            scale = 1;
        if (scale > 8)
            scale = 8;
        lastframe = now ();
    }
    framed = 1;
    display ();
}

static int
moving (void)
{
    return vf != 0 || vr != 0 || vu != 0 || vyaw != 0 || vpitch != 0 || morphing || buttons || tphase == T_GLIDE;
}

/* what to render next, if anything */
static void
schedule (void)
{
    /* a new view, or a new screen: what is running is out of date (a job
       still on its first frame is not, or a slow one would never end) */
    int changed = pass == P_NONE || redraw || memcmp (&job.scene, &cur, sizeof (cur)) != 0;
    if (running) {
        if (render_wait (0))
            finish_job ();
        else if (changed && pass != P_MOVING) {
            render_abort ();
            running = 0;
        } else
            return;
    }
    if (changed) {
        redraw = 0;
        if (moving ())
            start_job (P_MOVING);
        else if (pass == P_MOVING && scale > 1.01 && memcmp (&job.scene, &cur, sizeof (cur)) == 0)
            start_job (P_PREVIEW);
        else {
            samples = 0;
            start_job (scale > 1.01 || !framed ? P_PREVIEW : P_STILL);
        }
        return;
    }
    if (moving ())
        return;                 /* the same scene, still moving: nothing new */
    switch (pass) {
        case P_MOVING:
            if (scale > 1.01)
                start_job (P_PREVIEW);
            else
                samples = 0, start_job (P_STILL);
            break;
        case P_PREVIEW:
            samples = 0;
            start_job (P_STILL);
            break;
        case P_STILL:
            if (samples < maxsamples ())
                start_job (P_STILL);
            break;
    }
}

/* ---- flying ------------------------------------------------------------------- */

static void
motion_begins (void)
{
    if (resting) {
        undo_point ();
        resting = 0;
    }
    curname[0] = 0;
}

static double
clampv (double v, double m)
{
    return v > m ? m : v < -m ? -m : v;
}

static void
push (double *v, double by, double max)
{
    motion_begins ();
    if (touring)
        tour_stop ();
    *v = clampv (*v + by, max);
}

static void
physics (double dt)
{
    double decay = exp (-dt / 0.32), turn = exp (-dt / 0.2);
    if (dt > 0.1)
        dt = 0.1;
    if (vf != 0 || vr != 0 || vu != 0) {
        double d = render_distance (&cur, cur.pos), f[3], r[3], u[3], step, m[3], len;
        int i;
        if (d < 1e-6)
            d = 1e-6;
        if (d > scene_bound (&cur))
            d = scene_bound (&cur);
        scene_basis (&cur, f, r, u);
        for (i = 0; i < 3; i++)
            m[i] = f[i] * vf + r[i] * vr + u[i] * vu;
        len = sqrt (m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        /* the speed follows the distance to the surface, and a step never
           goes more than half of it: you slow down as you come close, and
           can not fly through */
        step = d * speedmul * 0.9 * dt;
        if (step * len > d * 0.5)
            step = d * 0.5 / len;
        for (i = 0; i < 3; i++)
            cur.pos[i] += m[i] * step;
    }
    cur.yaw += vyaw * dt;
    cur.pitch += vpitch * dt;
    if (cur.pitch > 1.55)
        cur.pitch = 1.55;
    if (cur.pitch < -1.55)
        cur.pitch = -1.55;
    vf *= decay, vr *= decay, vu *= decay;
    vyaw *= turn, vpitch *= turn;
    if (fabs (vf) < 0.02)
        vf = 0;
    if (fabs (vr) < 0.02)
        vr = 0;
    if (fabs (vu) < 0.02)
        vu = 0;
    if (fabs (vyaw) < 0.01)
        vyaw = 0;
    if (fabs (vpitch) < 0.01)
        vpitch = 0;
    if (morphing) {
        double p = scene_param (&cur), k = 1 - exp (-dt * 5);
        if (fabs (target - p) < 1e-3) {
            scene_setparam (&cur, target);
            morphing = 0;
        } else
            scene_setparam (&cur, p + (target - p) * k);
    }
    if (!moving () && !touring)
        resting = 1;
}

/* ---- places and the tour ------------------------------------------------------ */

static double
smooth (double t)
{
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}

static double
angle_lerp (double a, double b, double t)
{
    double d = fmod (b - a, 2 * M_PI);
    if (d > M_PI)
        d -= 2 * M_PI;
    if (d < -M_PI)
        d += 2 * M_PI;
    return a + d * t;
}

/* the camera on the way from a to b, t from 0 to 1: round the middle of
   the fractal (the distance from it and the direction eased separately),
   so the way goes round the fractal rather than through it */
static void
glide_at (const struct scene *a, const struct scene *b, double t, struct scene *o)
{
    double ra = sqrt (a->pos[0] * a->pos[0] + a->pos[1] * a->pos[1] + a->pos[2] * a->pos[2]);
    double rb = sqrt (b->pos[0] * b->pos[0] + b->pos[1] * b->pos[1] + b->pos[2] * b->pos[2]);
    double da[3], db[3], dot = 0, om, r, s = smooth (t), lift;
    int i;
    *o = *b;
    for (i = 0; i < 3; i++) {
        da[i] = ra > 1e-9 ? a->pos[i] / ra : 0;
        db[i] = rb > 1e-9 ? b->pos[i] / rb : 0;
        dot += da[i] * db[i];
    }
    dot = dot > 1 ? 1 : dot < -1 ? -1 : dot;
    om = acos (dot);
    /* a little further out halfway, the more the further round */
    lift = 1 + 0.25 * sin (M_PI * s) * om / M_PI;
    r = exp (log (ra > 1e-9 ? ra : 1e-9) * (1 - s) + log (rb > 1e-9 ? rb : 1e-9) * s) * lift;
    for (i = 0; i < 3; i++) {
        double d;
        if (om < 1e-4)
            d = da[i] * (1 - s) + db[i] * s;
        else
            d = (sin ((1 - s) * om) * da[i] + sin (s * om) * db[i]) / sin (om);
        o->pos[i] = d * r;
    }
    o->yaw = angle_lerp (a->yaw, b->yaw, s);
    o->pitch = a->pitch + (b->pitch - a->pitch) * s;
    o->fov = a->fov + (b->fov - a->fov) * s;
    o->power = a->power + (b->power - a->power) * s;
    o->scale = a->scale + (b->scale - a->scale) * s;
    o->angle = a->angle + (b->angle - a->angle) * s;
    for (i = 0; i < 4; i++)
        o->julia[i] = a->julia[i] + (b->julia[i] - a->julia[i]) * s;
    o->palshift = a->palshift + (b->palshift - a->palshift) * s;
    o->palette = s < 0.5 ? a->palette : b->palette;
}

/* the way is clear: nowhere on it is the camera inside the fractal */
static int
glide_clear (const struct scene *a, const struct scene *b)
{
    int i;
    if (a->fractal != b->fractal)
        return 0;
    for (i = 1; i < 48; i++) {
        struct scene s;
        glide_at (a, b, i / 48.0, &s);
        if (render_distance (&s, s.pos) <= 1e-5)
            return 0;
    }
    return 1;
}

static void
fly_to (int i)
{
    if (i < 0 || i >= nplaces)
        return;
    stop_moving ();
    if (tphase == T_OFF || !touring)
        undo_point ();
    tplace = i;
    tfrom = cur;
    tclock = 0;
    if (glide_clear (&cur, &places[i].scene)) {
        double d = 0;
        int k;
        for (k = 0; k < 3; k++)
            d += (cur.pos[k] - places[i].scene.pos[k]) * (cur.pos[k] - places[i].scene.pos[k]);
        tphase = T_GLIDE;
        tlen = 2.5 + 1.2 * sqrt (sqrt (d));
        if (tlen > 7)
            tlen = 7;
    } else {
        tphase = T_FADEOUT;
        tlen = 0.6;
    }
}

static void
arrived (void)
{
    snprintf (curname, sizeof (curname), "%s", places[tplace].name);
    snprintf (title, sizeof (title), "%s", places[tplace].name);
    title_until = now () + 4.5;
    textdirty = 1;
    resting = 1;
}

static void
tour_step (double dt)
{
    if (tphase == T_OFF)
        return;
    tclock += dt;
    switch (tphase) {
        case T_GLIDE:
            glide_at (&tfrom, &places[tplace].scene, tclock / tlen, &cur);
            if (tclock >= tlen) {
                cur = places[tplace].scene;
                arrived ();
                tphase = T_HOLD, tclock = 0, tlen = 8;
            }
            break;
        case T_FADEOUT:
            fade = 1 - smooth (tclock / tlen);
            if (tclock >= tlen) {
                cur = places[tplace].scene;
                tphase = T_FADEIN, tclock = 0, tlen = 0.9;
                fade = 0;
            }
            break;
        case T_FADEIN:
            /* the fade in waits for the first picture of the new place */
            if (!framed || memcmp (&job.scene, &cur, sizeof (cur)))
                tclock = 0;
            fade = smooth (tclock / tlen);
            if (tclock >= tlen) {
                fade = 1;
                arrived ();
                tphase = T_HOLD, tclock = 0, tlen = 8;
            }
            break;
        case T_HOLD:
            if (!touring) {
                tphase = T_OFF;
                break;
            }
            if (tclock >= tlen) {
                /* the tour goes on through the places that came with Calm */
                fly_to ((tplace + 1) % (nbuiltinplaces ? nbuiltinplaces : nplaces));
            }
            break;
    }
}

static void
tour_start (void)
{
    int i, next = 0;
    if (!nplaces)
        return;
    /* from the place you are at to the next one, else from the first */
    for (i = 0; i < nbuiltinplaces; i++)
        if (curname[0] && !strcmp (places[i].name, curname))
            next = (i + 1) % nbuiltinplaces;
    touring = 1;
    fly_to (next);
    uih_message (NULL, "Tour: any key ends it");
}

/* ---- the menus ---------------------------------------------------------------- */

static void
set_fractal (int f)
{
    stop_moving ();
    tour_stop ();
    undo_point ();
    {
        int lit = cur.lantern;
        scene_home (&cur, f);
        cur.lantern = lit;      /* the lantern goes with you */
    }
    curname[0] = 0;
    snprintf (title, sizeof (title), "%s", fractals[f].name);
    title_until = now () + 3;
    textdirty = 1;
}

static void m_fractal (const menuitem * it, dialogparam * p)
{
    set_fractal (it->iparam);
}

static int c_fractal (const menuitem * it)
{
    return cur.fractal == it->iparam;
}

static void m_new (const menuitem * it, dialogparam * p)
{
    set_fractal (cur.fractal);
}

static void
morph (int dir)
{
    static const double step[NFRACTALS] = { 0.5, 0.1, 0, 15, 0.1, 5 };
    double s = step[cur.fractal];
    if (s == 0) {
        uih_message (NULL, "The Menger sponge has nothing to morph");
        return;
    }
    if (!morphing) {
        motion_begins ();
        target = scene_param (&cur);
    }
    target += dir * s;
    /* keep the target inside what scene_setparam allows */
    {
        struct scene t = cur;
        scene_setparam (&t, target);
        target = scene_param (&t);
        if (cur.fractal == F_JULIA) {
            double p = scene_param (&cur);
            while (target - p > 180)
                target -= 360;
            while (target - p < -180)
                target += 360;
        }
    }
    morphing = 1;
    tour_stop ();
    {
        char s2[96];
        snprintf (s2, sizeof (s2), "%c%s: %.4g", toupper ((unsigned char) fractals[cur.fractal].param[0]), fractals[cur.fractal].param + 1, target);
        uih_message (NULL, s2);
    }
}

static void m_morphup (const menuitem * it, dialogparam * p)
{
    morph (1);
}

static void m_morphdown (const menuitem * it, dialogparam * p)
{
    morph (-1);
}

/* Fractal, Parameters: the morphing parameter of each fractal */
static menudialog d_power[] = { {"Power:", DIALOG_FLOAT}, {NULL} };
static menudialog d_scale[] = { {"Scale:", DIALOG_FLOAT}, {NULL} };
static menudialog d_julia[] = { {"c, 1 and i:", DIALOG_COORD}, {"c, j and k:", DIALOG_COORD}, {NULL} };
static menudialog d_twist[] = { {"Twist, degrees:", DIALOG_FLOAT}, {NULL} };
static menudialog d_none[] = { {NULL} };

static const menudialog *
g_params (const menuitem * it)
{
    switch (cur.fractal) {
        case F_BULB:
            d_power[0].deffloat = cur.power;
            return d_power;
        case F_BOX:
        case F_SIERPINSKI:
            d_scale[0].deffloat = cur.scale;
            return d_scale;
        case F_JULIA:
            d_julia[0].deffloat = cur.julia[0];
            d_julia[0].deffloat2 = cur.julia[1];
            d_julia[1].deffloat = cur.julia[2];
            d_julia[1].deffloat2 = cur.julia[3];
            return d_julia;
        case F_KALEIDO:
            d_twist[0].deffloat = cur.angle;
            return d_twist;
    }
    return d_none;
}

static void m_params (const menuitem * it, dialogparam * p)
{
    if (!p)
        return;
    undo_point ();
    stop_moving ();
    switch (cur.fractal) {
        case F_BULB:
        case F_BOX:
        case F_SIERPINSKI:
        case F_KALEIDO:
            scene_setparam (&cur, p[0].number);
            break;
        case F_JULIA:
            cur.julia[0] = p[0].dcoord[0];
            cur.julia[1] = p[0].dcoord[1];
            cur.julia[2] = p[1].dcoord[0];
            cur.julia[3] = p[1].dcoord[1];
            break;
    }
}

static void
set_palette (int n)
{
    undo_point ();
    cur.palette = (n % NPALETTES + NPALETTES) % NPALETTES;
    {
        char s[64];
        snprintf (s, sizeof (s), "Palette: %s", palettenames[cur.palette]);
        uih_message (NULL, s);
    }
}

static void m_palette (const menuitem * it, dialogparam * p)
{
    set_palette (it->iparam);
}

static int c_palette (const menuitem * it)
{
    return cur.palette == it->iparam;
}

static void m_nextpalette (const menuitem * it, dialogparam * p)
{
    set_palette (cur.palette + 1);
}

static void m_shift (const menuitem * it, dialogparam * p)
{
    cur.palshift = fmod (cur.palshift + it->iparam * 0.03125 + 10, 1);
    message ("Palette shifted to %.3g", cur.palshift);
}

static menudialog d_fov[] = { {"Field of view, degrees:", DIALOG_FLOAT}, {NULL} };
static const menudialog *
g_fov (const menuitem * it)
{
    d_fov[0].deffloat = cur.fov;
    return d_fov;
}

static void m_fov (const menuitem * it, dialogparam * p)
{
    if (!p)
        return;
    undo_point ();
    cur.fov = p[0].number < 5 ? 5 : p[0].number > 140 ? 140 : p[0].number;
}

static void m_undo (const menuitem * it, dialogparam * p)
{
    if (!nundo) {
        uih_message (NULL, "Nothing to undo");
        return;
    }
    tour_stop ();
    stop_moving ();
    redos[nredo++ % UNDOS] = cur;
    if (nredo > UNDOS)
        nredo = UNDOS;
    cur = undos[--nundo];
    curname[0] = 0;
    resting = 1;
}

static void m_redo (const menuitem * it, dialogparam * p)
{
    if (!nredo) {
        uih_message (NULL, "Nothing to redo");
        return;
    }
    tour_stop ();
    stop_moving ();
    if (nundo < UNDOS)
        undos[nundo++] = cur;
    cur = redos[--nredo];
    resting = 1;
}

static void m_stop (const menuitem * it, dialogparam * p)
{
    stop_moving ();
    tour_stop ();
}

static void m_tour (const menuitem * it, dialogparam * p)
{
    tour_start ();
}

static void m_place (const menuitem * it, dialogparam * p)
{
    touring = 0;
    fly_to (it->iparam);
}

static void m_quit (const menuitem * it, dialogparam * p)
{
    if (it->iparam)
        quit = 1;
}

/* File, Open place */
static menudialog d_open[] = { {"Place file:", DIALOG_IFILE, 0, "*.cpl"}, {NULL} };
static char openpattern[1400];

/* the picker starts in your own places folder */
static const menudialog *
g_open (const menuitem * it)
{
    const char *dir = place_userdir (1);
    if (dir) {
        snprintf (openpattern, sizeof (openpattern), "%s/*.cpl", dir);
        d_open[0].defstr = openpattern;
    }
    return d_open;
}

static void
open_place (const char *path)
{
    char *text = readfile (path), name[96];
    struct scene s;
    if (!text || !place_parse (text, &s, name, sizeof (name))) {
        uih_message (NULL, text ? "That is not a Calm place" : "Could not read that file");
        free (text);
        return;
    }
    free (text);
    places = realloc (places, (nplaces + 1) * sizeof (*places));
    memset (&places[nplaces], 0, sizeof (*places));
    places[nplaces].scene = s;
    snprintf (places[nplaces].name, sizeof (places[nplaces].name), "%s", name[0] ? name : "A place");
    nplaces++;
    touring = 0;
    fly_to (nplaces - 1);
}

static void m_open (const menuitem * it, dialogparam * p)
{
    if (p && p[0].dpath && p[0].dpath[0])
        open_place (p[0].dpath);
}

/* File, Save place: to your own places, under the name you give it */
static menudialog d_save[] = { {"Name:", DIALOG_STRING, 0, ""}, {NULL} };
static char savename[96];

static const menudialog *
g_save (const menuitem * it)
{
    snprintf (savename, sizeof (savename), "%s", curname[0] ? curname : "My place");
    d_save[0].defstr = savename;
    return d_save;
}

static void rebuild_places (void);

static void m_save (const menuitem * it, dialogparam * p)
{
    const char *dir = place_userdir (1);
    char file[160], path[1400];
    int i, k = 0;
    if (!p || !dir) {
        uih_message (NULL, "There is no folder to save places in");
        return;
    }
    /* the file name from the name: letters and digits, the rest dashes */
    for (i = 0; p[0].dstring[i] && k < 60; i++) {
        unsigned char c = p[0].dstring[i];
        if (isalnum (c))
            file[k++] = tolower (c);
        else if (k && file[k - 1] != '-')
            file[k++] = '-';
    }
    while (k && file[k - 1] == '-')
        k--;
    if (!k)
        k = snprintf (file, sizeof (file), "place");
    file[k] = 0;
    snprintf (path, sizeof (path), "%s/%s.cpl", dir, file);
    if (!place_write (path, &cur, p[0].dstring)) {
        uih_message (NULL, "Could not save the place");
        return;
    }
    snprintf (curname, sizeof (curname), "%s", p[0].dstring);
    places_load ();
    rebuild_places ();
    {
        char s[300];
        snprintf (s, sizeof (s), "Saved as %s.cpl, in Places, Your places", file);
        uih_message (NULL, s);
    }
}

/* File, Save image */
static menudialog d_img[] = {
    {"File:", DIALOG_OFILE, 0, "calm*.png"},
    {"Width:", DIALOG_INT, 1920},
    {"Height:", DIALOG_INT, 1080},
    {"Samples per pixel:", DIALOG_INT, 9},
    {NULL}
};

static void m_saveimg (const menuitem * it, dialogparam * p)
{
    struct job j;
    unsigned char *rgba;
    int w, h, n, i;
    if (!p)
        return;
    w = p[1].dint, h = p[2].dint, n = p[3].dint;
    if (w < 16 || h < 16 || w > 8192 || h > 8192) {
        uih_message (NULL, "Width and height go from 16 to 8192");
        return;
    }
    if (n < 1)
        n = 1;
    if (n > 64)
        n = 64;
    if (running)
        render_abort (), running = 0;
    memset (&j, 0, sizeof (j));
    j.scene = cur;
    j.q = quality_still;
    j.w = w, j.h = h, j.aspect = 1;
    j.accum = malloc ((size_t) w * h * 3 * sizeof (float));
    rgba = malloc ((size_t) w * h * 4);
    if (!j.accum || !rgba) {
        free (j.accum);
        free (rgba);
        uih_message (NULL, "Not enough memory for that size");
        return;
    }
    uih_message (NULL, "Rendering the image...");
    draw_text ();
    notcurses_render (nc);
    for (i = 0; i < n; i++) {
        j.sample = i;
        render_run (&j);
    }
    render_develop (j.accum, n, w, h, rgba, w * 4);
    if (png_write (p[0].dpath, rgba, w, h)) {
        char s[600];
        snprintf (s, sizeof (s), "Saved %s", p[0].dpath);
        uih_message (NULL, s);
    } else
        uih_message (NULL, "Could not save the image");
    free (j.accum);
    free (rgba);
    redraw = 1;
}

static int c_quality (const menuitem * it)
{
    switch (it->iparam) {
        case 0:
            return quality_still.shadows;
        case 1:
            return quality_still.ao != 0;
        case 2:
            return quality_still.glow;
        case 3:
            return quality_still.fog;
        default:
            return aa;
    }
}

static void m_quality (const menuitem * it, dialogparam * p)
{
    static const char *const names[] = { "Shadows", "Ambient occlusion", "Glow", "Fog", "Anti-aliasing" };
    int on = !c_quality (it);
    switch (it->iparam) {
        case 0:
            quality_still.shadows = on;
            break;
        case 1:
            quality_still.ao = on ? 5 : 0;
            break;
        case 2:
            quality_still.glow = quality_moving.glow = on;
            break;
        case 3:
            quality_still.fog = quality_moving.fog = on;
            break;
        default:
            aa = on;
    }
    {
        char s[64];
        snprintf (s, sizeof (s), "%s: %s", names[it->iparam], on ? "on" : "off");
        uih_message (NULL, s);
    }
    redraw = 1;
}

static int c_detail (const menuitem * it)
{
    return detail == it->iparam;
}

static void m_detail (const menuitem * it, dialogparam * p)
{
    detail = it->iparam;
    apply_detail ();
    redraw = 1;
}

static menudialog d_speed[] = { {"Flying speed (1 is normal):", DIALOG_FLOAT}, {NULL} };
static const menudialog *
g_speed (const menuitem * it)
{
    d_speed[0].deffloat = speedmul;
    return d_speed;
}

static void m_speed (const menuitem * it, dialogparam * p)
{
    if (p)
        speedmul = p[0].number < 0.05 ? 0.05 : p[0].number > 20 ? 20 : p[0].number;
}

static void m_recalc (const menuitem * it, dialogparam * p)
{
    redraw = 1;
}

static void
set_blitter (int m)
{
    if (m < 0 || m >= NBLITTERS)
        return;
    blitchoice = m;
    blitmsg = 1;
    setup_screen ();
}

static void m_blitter (const menuitem * it, dialogparam * p)
{
    set_blitter (it->iparam);
}

static int c_blitter (const menuitem * it)
{
    return blitchoice == it->iparam;
}

static void m_nextblitter (const menuitem * it, dialogparam * p)
{
    set_blitter ((blitchoice + 1) % NBLITTERS);
}

static void m_menubar (const menuitem * it, dialogparam * p)
{
    ncgui_setbar (!ncgui_barrows ());
    setup_screen ();
}

static int c_menubar (const menuitem * it)
{
    return ncgui_barrows ();
}

static void m_lantern (const menuitem * it, dialogparam * p)
{
    undo_point ();
    cur.lantern = !cur.lantern;
    uih_message (NULL, cur.lantern ? "Lantern lit" : "Lantern out");
}

static int c_lantern (const menuitem * it)
{
    return cur.lantern;
}

static void m_orbit (const menuitem * it, dialogparam * p)
{
    orbitmode = !orbitmode;
    uih_message (NULL, orbitmode ? "Orbit: dragging turns the fractal round the middle of what you see" : "Orbit off: dragging looks round");
}

static int c_orbit (const menuitem * it)
{
    return orbitmode;
}

static void m_hud (const menuitem * it, dialogparam * p)
{
    hud = !hud;
    textdirty = 1;
}

static int c_hud (const menuitem * it)
{
    return hud;
}

static void m_help (const menuitem * it, dialogparam * p)
{
    ncgui_help (it->pparam ? (const char *) it->pparam : "main");
}

#define F(f) ((menufunc) (f))
static const menuitem items[] = {
    {"root", NULL, "File", "file", MENU_SUBMENU},
    {"root", NULL, "Edit", "edit", MENU_SUBMENU},
    {"root", NULL, "Fractal", "fractal", MENU_SUBMENU},
    {"root", NULL, "Places", "places", MENU_SUBMENU},
    {"root", NULL, "Calculation", "calc", MENU_SUBMENU},
    {"root", NULL, "View", "ui", MENU_SUBMENU},
    {"root", NULL, "Help", "helpmenu", MENU_SUBMENU},

    {"file", NULL, "New", "newstart", MENU_NOPARAM, 0, F (m_new)},
    {"file", NULL, "Open place", "loadplace", MENU_DIALOG, 0, F (m_open), 0, d_open, NULL, g_open},
    {"file", "s", "Save place", "saveplace", MENU_CUSTOMDIALOG, 0, F (m_save), 0, NULL, NULL, g_save},
    {"file", NULL, "", NULL, MENU_SEPARATOR},
    {"file", NULL, "Save image", "saveimg", MENU_DIALOG, 0, F (m_saveimg), 0, d_img},
    {"file", NULL, "", NULL, MENU_SEPARATOR},
    {"file", "q", "Quit", "quitmenu", MENU_SUBMENU},
    {"quitmenu", NULL, "Exit now", "quit", MENU_INT, 0, F (m_quit), 1},
    {"quitmenu", NULL, "Not yet", "noquit", MENU_INT, 0, F (m_quit), 0},

    {"edit", "u", "Undo", "undo", MENU_NOPARAM, 0, F (m_undo)},
    {"edit", NULL, "Redo", "redo", MENU_NOPARAM, 0, F (m_redo)},
    {"edit", NULL, "", NULL, MENU_SEPARATOR},
    {"edit", "Space", "Stop", "stop", MENU_NOPARAM, 0, F (m_stop)},

    {"fractal", "1", "Mandelbulb", "mandelbulb", MENU_INT, MENUFLAG_RADIO, F (m_fractal), F_BULB, NULL, c_fractal},
    {"fractal", "2", "Mandelbox", "mandelbox", MENU_INT, MENUFLAG_RADIO, F (m_fractal), F_BOX, NULL, c_fractal},
    {"fractal", "3", "Menger sponge", "menger", MENU_INT, MENUFLAG_RADIO, F (m_fractal), F_MENGER, NULL, c_fractal},
    {"fractal", "4", "Quaternion Julia", "julia", MENU_INT, MENUFLAG_RADIO, F (m_fractal), F_JULIA, NULL, c_fractal},
    {"fractal", "5", "Sierpinski tetrahedron", "sierpinski", MENU_INT, MENUFLAG_RADIO, F (m_fractal), F_SIERPINSKI, NULL, c_fractal},
    {"fractal", "6", "Kaleidoscope", "kaleidoscope", MENU_INT, MENUFLAG_RADIO, F (m_fractal), F_KALEIDO, NULL, c_fractal},
    {"fractal", NULL, "", NULL, MENU_SEPARATOR},
    {"fractal", "]", "Morph forward", "morphup", MENU_NOPARAM, 0, F (m_morphup)},
    {"fractal", "[", "Morph back", "morphdown", MENU_NOPARAM, 0, F (m_morphdown)},
    {"fractal", NULL, "Parameters", "params", MENU_CUSTOMDIALOG, 0, F (m_params), 0, NULL, NULL, g_params},
    {"fractal", NULL, "", NULL, MENU_SEPARATOR},
    {"fractal", NULL, "Palette", "palettemenu", MENU_SUBMENU},
    {"fractal", NULL, "Field of view", "fov", MENU_CUSTOMDIALOG, 0, F (m_fov), 0, NULL, NULL, g_fov},

    {"palettemenu", NULL, "Named palettes", "namedpalettes", MENU_SUBMENU},
    {"palettemenu", "g", "Next named palette", "nextpalette", MENU_NOPARAM, 0, F (m_nextpalette)},
    {"palettemenu", NULL, "", NULL, MENU_SEPARATOR},
    {"palettemenu", "+", "Shift one forward", "fshift", MENU_INT, 0, F (m_shift), 1},
    {"palettemenu", "-", "Shift one backward", "bshift", MENU_INT, 0, F (m_shift), -1},
    {"namedpalettes", NULL, "Ember", "npalette0", MENU_INT, MENUFLAG_RADIO, F (m_palette), 0, NULL, c_palette},
    {"namedpalettes", NULL, "Ice", "npalette1", MENU_INT, MENUFLAG_RADIO, F (m_palette), 1, NULL, c_palette},
    {"namedpalettes", NULL, "Nebula", "npalette2", MENU_INT, MENUFLAG_RADIO, F (m_palette), 2, NULL, c_palette},
    {"namedpalettes", NULL, "Ocean", "npalette3", MENU_INT, MENUFLAG_RADIO, F (m_palette), 3, NULL, c_palette},
    {"namedpalettes", NULL, "Gold", "npalette4", MENU_INT, MENUFLAG_RADIO, F (m_palette), 4, NULL, c_palette},
    {"namedpalettes", NULL, "Forest", "npalette5", MENU_INT, MENUFLAG_RADIO, F (m_palette), 5, NULL, c_palette},
    {"namedpalettes", NULL, "Sunset", "npalette6", MENU_INT, MENUFLAG_RADIO, F (m_palette), 6, NULL, c_palette},
    {"namedpalettes", NULL, "Magma", "npalette7", MENU_INT, MENUFLAG_RADIO, F (m_palette), 7, NULL, c_palette},
    {"namedpalettes", NULL, "Viridis", "npalette8", MENU_INT, MENUFLAG_RADIO, F (m_palette), 8, NULL, c_palette},

    {"calc", NULL, "Shadows", "shadows", MENU_INT, MENUFLAG_CHECKBOX, F (m_quality), 0, NULL, c_quality},
    {"calc", NULL, "Ambient occlusion", "occlusion", MENU_INT, MENUFLAG_CHECKBOX, F (m_quality), 1, NULL, c_quality},
    {"calc", NULL, "Glow", "glow", MENU_INT, MENUFLAG_CHECKBOX, F (m_quality), 2, NULL, c_quality},
    {"calc", NULL, "Fog", "fog", MENU_INT, MENUFLAG_CHECKBOX, F (m_quality), 3, NULL, c_quality},
    {"calc", NULL, "Anti-aliasing", "antialiasing", MENU_INT, MENUFLAG_CHECKBOX, F (m_quality), 4, NULL, c_quality},
    {"calc", NULL, "", NULL, MENU_SEPARATOR},
    {"calc", NULL, "Detail", "detail", MENU_SUBMENU},
    {"calc", NULL, "Flying speed", "speed", MENU_CUSTOMDIALOG, 0, F (m_speed), 0, NULL, NULL, g_speed},
    {"calc", NULL, "", NULL, MENU_SEPARATOR},
    {"calc", "r", "Recalculate", "recalculate", MENU_NOPARAM, 0, F (m_recalc)},
    {"detail", NULL, "Fast", "detailfast", MENU_INT, MENUFLAG_RADIO, F (m_detail), 0, NULL, c_detail},
    {"detail", NULL, "Balanced", "detailbalanced", MENU_INT, MENUFLAG_RADIO, F (m_detail), 1, NULL, c_detail},
    {"detail", NULL, "Fine", "detailfine", MENU_INT, MENUFLAG_RADIO, F (m_detail), 2, NULL, c_detail},

    {"ui", NULL, "Renderer", "renderer", MENU_SUBMENU},
    {"ui", NULL, "", NULL, MENU_SEPARATOR},
    {"ui", "t", "Menu bar", "nc_menubar", MENU_NOPARAM, MENUFLAG_CHECKBOX, F (m_menubar), 0, NULL, c_menubar},
    {"ui", "l", "Coordinates", "ministatus", MENU_NOPARAM, MENUFLAG_CHECKBOX, F (m_hud), 0, NULL, c_hud},
    {"ui", "f", "Lantern", "lantern", MENU_NOPARAM, MENUFLAG_CHECKBOX, F (m_lantern), 0, NULL, c_lantern},
    {"ui", "o", "Orbit", "orbit", MENU_NOPARAM, MENUFLAG_CHECKBOX, F (m_orbit), 0, NULL, c_orbit},

    {"helpmenu", "h", "Help", "help", MENU_NOPARAM, 0, F (m_help)},
    {"helpmenu", NULL, "", NULL, MENU_SEPARATOR},
    {"helpmenu", NULL, "Flying", "helpfly", MENU_NOPARAM, 0, F (m_help), 0, "fly"},
    {"helpmenu", NULL, "The fractals", "helpfractals", MENU_NOPARAM, 0, F (m_help), 0, "fractals"},
    {"helpmenu", NULL, "Places and the tour", "helpplaces", MENU_NOPARAM, 0, F (m_help), 0, "places"},
    {"helpmenu", NULL, "Keys", "helpkeys", MENU_NOPARAM, 0, F (m_help), 0, "keys"},
};

/* View, Renderer and Places are made when Calm starts */
static menuitem rendereritems[NBLITTERS + 2];
static char rendershort[NBLITTERS][16];

static void
build_renderers (void)
{
    int i;
    memset (rendereritems, 0, sizeof (rendereritems));
    for (i = 0; i < NBLITTERS; i++) {
        menuitem *it = &rendereritems[i];
        snprintf (rendershort[i], sizeof (rendershort[i]), "renderer%i", i);
        it->menuname = "renderer";
        it->shortname = rendershort[i];
        it->type = MENU_INT;
        it->flags = MENUFLAG_RADIO;
        it->iparam = i;
        it->name = i ? blitnames[i] : bestname;
        it->function = F (m_blitter);
        it->control = c_blitter;
    }
    rendereritems[i].menuname = "renderer";
    rendereritems[i].type = MENU_SEPARATOR;
    rendereritems[i].name = "";
    i++;
    rendereritems[i].menuname = "renderer";
    rendereritems[i].key = "n";
    rendereritems[i].shortname = "nextrenderer";
    rendereritems[i].type = MENU_NOPARAM;
    rendereritems[i].name = "Next renderer";
    rendereritems[i].function = F (m_nextblitter);
    menu_add (rendereritems, NBLITTERS + 2);
}

static menuitem *placeitems;
static char (*placeshort)[16];

static void
rebuild_places (void)
{
    int i, n = 0, last = -1, own = 0;
    if (placeitems)
        menu_remove (placeitems);
    free (placeitems);
    free (placeshort);
    placeitems = calloc (nplaces * 2 + 8, sizeof (*placeitems));
    placeshort = calloc (nplaces + 1, sizeof (*placeshort));
    placeitems[n].menuname = "places";
    placeitems[n].key = "w";
    placeitems[n].name = "Tour";
    placeitems[n].shortname = "tour";
    placeitems[n].type = MENU_NOPARAM;
    placeitems[n].function = F (m_tour);
    n++;
    for (i = 0; i < nplaces; i++) {
        const char *menu = i < nbuiltinplaces ? "places" : "ownplaces";
        if (i < nbuiltinplaces && places[i].scene.fractal != last) {
            placeitems[n].menuname = "places";
            placeitems[n].type = MENU_SEPARATOR;
            placeitems[n].name = "";
            n++;
            last = places[i].scene.fractal;
        }
        if (i >= nbuiltinplaces && !own) {
            placeitems[n].menuname = "places";
            placeitems[n].type = MENU_SEPARATOR;
            placeitems[n].name = "";
            n++;
            placeitems[n].menuname = "places";
            placeitems[n].type = MENU_SUBMENU;
            placeitems[n].name = "Your places";
            placeitems[n].shortname = "ownplaces";
            n++;
            own = 1;
        }
        snprintf (placeshort[i], sizeof (placeshort[i]), "place%i", i);
        placeitems[n].menuname = menu;
        placeitems[n].name = places[i].name;
        placeitems[n].shortname = placeshort[i];
        placeitems[n].type = MENU_INT;
        placeitems[n].iparam = i;
        placeitems[n].function = F (m_place);
        n++;
    }
    menu_add (placeitems, n);
}

void
ui_menuactivate (const menuitem * it, dialogparam * p)
{
    if (!it)
        return;
    if (it->type == MENU_SUBMENU) {
        ncgui_menu (it->shortname);
        return;
    }
    if ((it->type == MENU_DIALOG || it->type == MENU_CUSTOMDIALOG) && !p) {
        const menudialog *d = menu_getdialog (NULL, it);
        if (d && d[0].question) {
            ncgui_dialog (it->shortname);
            return;
        }
    }
    if (it->function)
        it->function (it, p);
    if (p)
        menu_destroydialog (it, p, NULL);
    ncgui_refresh ();
}

void
ui_help (const char *page)
{
    size_t n = strlen (page);
    if (n > 4 && !strcmp (page + n - 4, ".cpl")) {
        int i;
        for (i = 0; i < nplaces; i++)
            if (place_is (&places[i], page)) {
                touring = 0;
                fly_to (i);
                return;
            }
        return;
    }
    ncgui_help (page);
}

void
ui_menu (const char *menu)
{
    ncgui_menu (menu);
}

/* ---- input, as XaoS's driver reads it ----------------------------------------- */

static void
mouse_at (const ncinput * ni)
{
    int y = ni->y - (int) top;
    if (ni->x < 0 || ni->y < 0)
        return;
    mousex = ni->x * cellw + cellw / 2;
    mousey = y * cellh + cellh / 2;
    if (cpixw && cpixh) {
        if (ni->xpx >= 0 && ni->xpx < (int) cpixw)
            mousex = ni->x * cellw + ni->xpx * cellw / (int) cpixw;
        if (ni->ypx >= 0 && ni->ypx < (int) cpixh)
            mousey = y * cellh + ni->ypx * cellh / (int) cpixh;
    }
}

/* the centre of mass of the fractal in view: points through the volume
   the picture looks into, weighted by the volume each stands for (it grows
   with the square of the distance), averaged where they are inside the
   fractal. From outside its bounding sphere each ray is sampled right
   through it, back included, so a fractal seen whole turns round its own
   middle; from inside, to three times the distance of the surfaces in
   front, so you turn round the part you are in. The fractal's own middle
   when nothing is found */
#define PIVOT_COLS 24
#define PIVOT_ROWS 14
#define PIVOT_DEPTH 40
static void
find_pivot (double out[3])
{
    double f[3], r[3], u[3], tany, tanx, bound, cc, far = 0, sum[3] = { 0, 0, 0 }, wsum = 0;
    double rays[PIVOT_ROWS * PIVOT_COLS][3];
    int gx, gy, i, k, n = 0, hits = 0, inside;
    scene_basis (&cur, f, r, u);
    tany = tan (cur.fov * M_PI / 360);
    tanx = tany * (imgh ? (double) imgw * aspect / imgh : 16.0 / 9);
    bound = scene_bound (&cur);
    cc = cur.pos[0] * cur.pos[0] + cur.pos[1] * cur.pos[1] + cur.pos[2] * cur.pos[2];
    inside = cc < bound * bound;
    for (gy = 0; gy < PIVOT_ROWS; gy++)
        for (gx = 0; gx < PIVOT_COLS; gx++, n++) {
            double *rd = rays[n], len = 0;
            double uu = (2 * (gx + 0.5) / PIVOT_COLS - 1) * tanx;
            double vv = (1 - 2 * (gy + 0.5) / PIVOT_ROWS) * tany;
            for (i = 0; i < 3; i++) {
                rd[i] = f[i] + r[i] * uu + u[i] * vv;
                len += rd[i] * rd[i];
            }
            len = sqrt (len);
            for (i = 0; i < 3; i++)
                rd[i] /= len;
            if (inside) {
                /* how far the surface in front is */
                double p[3], t = 0, d;
                for (k = 0; k < 200 && t < 2 * bound; k++) {
                    for (i = 0; i < 3; i++)
                        p[i] = cur.pos[i] + rd[i] * t;
                    d = render_distance (&cur, p);
                    if (d < 1e-3 * (t > 1e-3 ? t : 1e-3)) {
                        far += t;
                        hits++;
                        break;
                    }
                    t += d;
                }
            }
        }
    far = inside ? (hits ? 3 * far / hits : bound) : 0;
    for (n = 0; n < PIVOT_ROWS * PIVOT_COLS; n++) {
        double *rd = rays[n], t0, t1, dt;
        if (inside)
            t0 = 0, t1 = far;
        else {
            /* the chord of the bounding sphere */
            double bb = cur.pos[0] * rd[0] + cur.pos[1] * rd[1] + cur.pos[2] * rd[2];
            double disc = bb * bb - (cc - bound * bound);
            if (disc <= 0)
                continue;
            disc = sqrt (disc);
            t0 = -bb - disc, t1 = -bb + disc;
            if (t1 <= 0)
                continue;
            if (t0 < 0)
                t0 = 0;
        }
        dt = (t1 - t0) / PIVOT_DEPTH;
        for (k = 0; k < PIVOT_DEPTH; k++) {
            double p[3], t = t0 + (k + 0.5) * dt;
            for (i = 0; i < 3; i++)
                p[i] = cur.pos[i] + rd[i] * t;
            if (render_distance (&cur, p) < 0.5 * dt) {
                for (i = 0; i < 3; i++)
                    sum[i] += p[i] * t * t;
                wsum += t * t;
            }
        }
    }
    for (i = 0; i < 3; i++)
        out[i] = wsum > 0 ? sum[i] / wsum : 0;
}

/* turn v by angle a round the unit axis k (Rodrigues) */
static void
turn (double v[3], const double k[3], double a)
{
    double c = cos (a), s = sin (a), kv = k[0] * v[0] + k[1] * v[1] + k[2] * v[2], x[3];
    x[0] = k[1] * v[2] - k[2] * v[1];
    x[1] = k[2] * v[0] - k[0] * v[2];
    x[2] = k[0] * v[1] - k[1] * v[0];
    for (int i = 0; i < 3; i++)
        v[i] = v[i] * c + x[i] * s + k[i] * kv * (1 - c);
}

/* orbit the camera round pivot: across the picture turns round the
   upright through the pivot, up and down tips over it; the camera and the
   way it looks turn together, as one, so the pivot stays where it is in
   the picture */
static void
orbit (int dx, int dy)
{
    static const double up[3] = { 0, 1, 0 };
    double v[3], f[3], r[3], u[3], k[3], np[3], rad, el, nel, kl, step = 3.0 / imgh;
    int i;
    for (i = 0; i < 3; i++)
        v[i] = cur.pos[i] - pivot[i];
    rad = sqrt (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (rad < 1e-12)
        return;
    scene_basis (&cur, f, r, u);
    /* the picture follows the pointer, as if the fractal were held */
    turn (v, up, -dx * step * aspect);
    turn (f, up, -dx * step * aspect);
    el = asin (v[1] / rad);
    nel = el + dy * step;
    if (nel > 1.5)
        nel = 1.5;
    if (nel < -1.5)
        nel = -1.5;
    /* tip over round the level axis across v */
    k[0] = v[1] * up[2] - v[2] * up[1];
    k[1] = v[2] * up[0] - v[0] * up[2];
    k[2] = v[0] * up[1] - v[1] * up[0];
    kl = sqrt (k[0] * k[0] + k[1] * k[1] + k[2] * k[2]);
    if (kl > 1e-12) {
        for (i = 0; i < 3; i++)
            k[i] /= kl;
        turn (v, k, nel - el);
        turn (f, k, nel - el);
    }
    for (i = 0; i < 3; i++)
        np[i] = pivot[i] + v[i];
    /* never into the fractal: a step that would end inside it is not
       taken */
    if (render_distance (&cur, np) < 1e-3 * rad)
        return;
    for (i = 0; i < 3; i++)
        cur.pos[i] = np[i];
    cur.yaw = atan2 (-f[0], -f[2]);
    cur.pitch = asin (f[1] < -1 ? -1 : f[1] > 1 ? 1 : f[1]);
    if (cur.pitch > 1.55)
        cur.pitch = 1.55;
    if (cur.pitch < -1.55)
        cur.pitch = -1.55;
}

static void
mouse_event (uint32_t id, const ncinput * ni)
{
    int kind, b = 0, taken;
    mouse_at (ni);
    if (id == NCKEY_BUTTON4 || id == NCKEY_BUTTON5) {
        if (ni->evtype == NCTYPE_RELEASE)
            return;
        kind = id == NCKEY_BUTTON4 ? NCG_WHEELUP : NCG_WHEELDOWN;
    } else if (id == NCKEY_MOTION) {
        kind = buttons ? NCG_DRAG : NCG_MOVE;
    } else if (id >= NCKEY_BUTTON1 && id <= NCKEY_BUTTON3) {
        b = id == NCKEY_BUTTON1 ? 1 : id == NCKEY_BUTTON2 ? 2 : 4;
        if (ni->evtype == NCTYPE_RELEASE)
            kind = NCG_RELEASE;
        else if (buttons & b)
            kind = NCG_DRAG;
        else
            kind = NCG_PRESS;
    } else
        return;
    taken = ncgui_mouse (kind, b, ni->x, ni->y);
    if (taken && kind != NCG_RELEASE)
        return;
    switch (kind) {
        case NCG_PRESS:
            if (touring)
                tour_stop ();
            if (tphase != T_OFF)
                tphase = T_OFF, fade = 1;
            buttons |= b;
            dragx = mousex, dragy = mousey;
            /* Ctrl with the left button, or the left button in orbit
               mode, orbits round the middle of what is seen */
            orbiting = b == 1 && (orbitmode || (ni->modifiers & NCKEY_MOD_CTRL));
            if (orbiting)
                find_pivot (pivot);
            motion_begins ();
            break;
        case NCG_RELEASE:
            buttons &= ~b;
            if (b == 1)
                orbiting = 0;
            break;
        case NCG_DRAG:
            {
                /* the left button looks round: across the picture is the
                   field of view; the right one slides the camera */
                double px = 2 * tan (cur.fov * M_PI / 360) / imgh;
                int dx = mousex - dragx, dy = mousey - dragy;
                dragx = mousex, dragy = mousey;
                if ((buttons & 1) && orbiting)
                    orbit (dx, dy);
                else if (buttons & 1) {
                    cur.yaw -= dx * px * aspect;
                    cur.pitch -= dy * px;
                    if (cur.pitch > 1.55)
                        cur.pitch = 1.55;
                    if (cur.pitch < -1.55)
                        cur.pitch = -1.55;
                } else if (buttons & 6) {
                    double f[3], r[3], u[3], d = render_distance (&cur, cur.pos) * 1.5;
                    int i;
                    scene_basis (&cur, f, r, u);
                    for (i = 0; i < 3; i++)
                        cur.pos[i] += (-r[i] * dx * aspect + u[i] * dy) * px * d;
                }
            }
            break;
        case NCG_WHEELUP:
        case NCG_WHEELDOWN:
            if (!taken)
                push (&vf, kind == NCG_WHEELUP ? 0.5 : -0.5, 2.2);
            break;
    }
}

static void
key (uint32_t id, const ncinput * ni)
{
    uint32_t ch = ni->eff_text[0] ? ni->eff_text[0] : id;
    const menuitem *it;
    if (ch == id && (ni->modifiers & NCKEY_MOD_SHIFT) && id >= 'a' && id <= 'z')
        ch -= 'a' - 'A';
    switch (id) {
        case NCKEY_UP:
            push (&vf, 0.7, 2.2);
            return;
        case NCKEY_DOWN:
            push (&vf, -0.7, 2.2);
            return;
        case NCKEY_LEFT:
            if (ni->modifiers & NCKEY_MOD_SHIFT)
                push (&vr, -0.7, 2);
            else
                push (&vyaw, 0.5, 1.4);
            return;
        case NCKEY_RIGHT:
            if (ni->modifiers & NCKEY_MOD_SHIFT)
                push (&vr, 0.7, 2);
            else
                push (&vyaw, -0.5, 1.4);
            return;
        case NCKEY_PGUP:
            push (&vu, 0.7, 2);
            return;
        case NCKEY_PGDOWN:
            push (&vu, -0.7, 2);
            return;
        case NCKEY_HOME:
            push (&vpitch, 0.4, 1.2);
            return;
        case NCKEY_END:
            push (&vpitch, -0.4, 1.2);
            return;
    }
    if (ni->modifiers & (NCKEY_MOD_CTRL | NCKEY_MOD_ALT))
        return;
    if (ch == ' ') {
        m_stop (NULL, NULL);
        return;
    }
    /* W, A, S and D with Shift fly too: w and s themselves are the tour
       and Save place, as in XaoS */
    switch (ch) {
        case 'W':
            push (&vf, 0.7, 2.2);
            return;
        case 'S':
            push (&vf, -0.7, 2.2);
            return;
        case 'A':
            push (&vr, -0.7, 2);
            return;
        case 'D':
            push (&vr, 0.7, 2);
            return;
    }
    if (ch < 128 && (it = menu_findkey (ch)) != NULL)
        ui_menuactivate (it, NULL);
}

static void
events (double wait)
{
    ncinput ni;
    uint32_t id;
    for (;;) {
        if (wait > 0) {
            struct timespec ts;
            int t = ncgui_timeout ();
            double w = wait;
            if (t >= 0 && t / 1000.0 < w)
                w = t / 1000.0;
            ts.tv_sec = (time_t) w;
            ts.tv_nsec = (long) ((w - ts.tv_sec) * 1e9);
            id = notcurses_get (nc, &ts, &ni);
        } else if (wait < 0)
            id = notcurses_get_blocking (nc, &ni);
        else
            id = notcurses_get_nblock (nc, &ni);
        wait = 0;
        if (id == 0 || id == (uint32_t) - 1)
            break;
        if (nckey_mouse_p (id)) {
            mouse_event (id, &ni);
            continue;
        }
        if (ni.evtype == NCTYPE_RELEASE)
            continue;
        if (id == NCKEY_RESIZE) {
            setup_screen ();
            continue;
        }
        if ((ni.modifiers & NCKEY_MOD_CTRL) && (id == 'c' || id == 'C')) {
            quit = 1;
            continue;
        }
        /* the tour plays until a key is pressed, any key */
        if (!ncgui_modal () && touring) {
            tour_stop ();
            uih_message (NULL, "Tour ended: explore from here");
            continue;
        }
        if (ncgui_key (id, &ni))
            continue;
        key (id, &ni);
    }
    ncgui_tick ();
    if (ncgui_draw (0))
        notcurses_render (nc);
}

static void
nc_atexit (void)
{
    if (nc)
        notcurses_stop (nc), nc = NULL;
}

int
tui_main (const struct scene *s, const char *name, const char *blitparam, int tour)
{
    struct notcurses_options opts;
    double last;
    int i;
#ifndef _WIN32
    int err;
#endif
    cur = *s;
    snprintf (curname, sizeof (curname), "%s", name ? name : "");
    if (blitparam) {
        for (i = 0; i < NBLITTERS; i++)
            if (!strcmp (blitparam, blitshort[i]))
                blitchoice = i;
    }
    memset (&opts, 0, sizeof (opts));
    opts.flags = NCOPTION_SUPPRESS_BANNERS;
    opts.loglevel = NCLOGLEVEL_SILENT;
    /* with no terminfo entry for $TERM (a newer terminal over ssh, a bare
       container), carry on as an xterm, built into our ncurses */
#ifndef _WIN32
    if (setupterm (NULL, 1, &err) != 0)
        opts.termtype = "xterm-256color";
    else
        del_curterm (cur_term);
#endif
    nc = notcurses_core_init (&opts, NULL);
    if (!nc) {
        fprintf (stderr, "calm: could not start the terminal\n");
        return 1;
    }
    atexit (nc_atexit);
    setlocale (LC_NUMERIC, "C");
    notcurses_linesigs_disable (nc);
    notcurses_mice_enable (nc, NCMICE_ALL_EVENTS);
    notcurses_cursor_disable (nc);
    {
        const char *t = notcurses_detected_terminal (nc);
        multiplexer = t && (!strncmp (t, "tmux", 4) || !strncmp (t, "screen", 6) || !strncmp (t, "GNU screen", 10));
    }
    stdp = notcurses_stdplane (nc);
    ncplane_set_base (stdp, " ", 0, 0);
    ncgui_start (nc);
    menu_add (items, (int) (sizeof (items) / sizeof (*items)));
    build_renderers ();
    rebuild_places ();
    apply_detail ();
    setup_screen ();
    if (tour)
        tour_start ();
    else if (curname[0]) {
        snprintf (title, sizeof (title), "%s", curname);
        title_until = now () + 4;
    } else
        uih_message (NULL, "Drag to look, wheel or arrows to fly, h for help");
    last = now ();
    while (!quit) {
        double t = now (), dt = t - last, wait;
        int animating;
        last = t;
        physics (dt);
        tour_step (dt);
        schedule ();
        animating = moving () || tphase == T_FADEOUT || tphase == T_FADEIN;
        if (tphase == T_FADEOUT || tphase == T_FADEIN)
            display ();
        /* a message or title that is due to go, or the coordinates while
           moving, need the text drawn again */
        if (textdirty || (msg[0] && msg_until <= t) || (title[0] && title_until <= t) || (hud && animating && !running)) {
            textdirty = 0;
            if (msg_until <= t)
                msg[0] = 0;
            if (title_until <= t)
                title[0] = 0;
            draw_text ();
            if (ncgui_visible ())
                ncgui_draw (1);
            notcurses_render (nc);
        }
        if (running)
            wait = 0.004;
        else if (animating)
            wait = 0.012;
        else {
            /* nothing to do: sleep until input, the next message or the
               tour's next step */
            wait = -1;
            if (msg[0])
                wait = msg_until - t;
            if (title[0] && (wait < 0 || title_until - t < wait))
                wait = title_until - t;
            if (tphase == T_HOLD && (wait < 0 || tlen - tclock < wait))
                wait = tlen - tclock;
            if (wait == 0)
                wait = 0.001;
        }
        events (wait);
    }
    if (running)
        render_abort ();
    ncgui_stop ();
    notcurses_stop (nc);
    nc = NULL;
    return 0;
}
