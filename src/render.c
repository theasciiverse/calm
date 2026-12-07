/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * The renderer: one ray per pixel (and more, jittered, for anti-aliasing),
 * marched along the fractal's distance estimate, then lit by a warm key
 * light with soft shadows, a cool fill light, sky light, ambient occlusion
 * and a rim, coloured by the orbit trap through a named palette, fogged
 * into a background of the palette's darkest colour, and with a glow
 * where rays passed close to the surface.
 *
 * shade_pixel () does all of that for one sample and is the one kernel:
 * a GPU version would be that function as a shader. The worker threads
 * take rows of a job in turn; the main thread stays free for the
 * terminal, and can abort a job when the view moves on.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#ifndef _WIN32
#include <signal.h>
#endif
#include <unistd.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif
#include "calm.h"

#define LUT 512

/* everything shade_pixel needs, worked out once per job */
struct frame
{
    struct fparams fp;
    float ro[3], fw[3], rt[3], up[3];
    float tanx, tany;           /* half the view, horizontally and vertically */
    float pix;                  /* one pixel's angle, radians */
    float bound;
    float fudge;                /* a step is this much of the estimate */
    float tscale, tshift;       /* orbit trap to palette */
    float lut[LUT][3];          /* the palette, linear */
    float dark[3], bright[3];   /* its darkest and brightest colours */
    float vivid[3];             /* its most colourful, for the glow */
    float key[3], fill[3];      /* the lights' directions */
    float keyc[3], fillc[3], skyc[3];
    int torch;                  /* the explorer's torch */
    float lamp[3], lampr;       /* where it is held, and how far it reaches */
    float beam[3];              /* where it points: where you look */
    float halo;                 /* how wide the glow is */
    int w, h;
    struct quality q;
};

static float
srgb2lin (int c)
{
    return powf (c / 255.f, 2.2f);
}

static float
lum (const float *c)
{
    return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
}

static void
norm3 (float *v)
{
    float l = sqrtf (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 0)
        v[0] /= l, v[1] /= l, v[2] /= l;
}

static void
frame_make (struct frame *F, const struct job *j)
{
    const struct scene *s = &j->scene;
    double f[3], r[3], u[3], camde;
    int i;
    float dmin = 1e9f, dmax = -1, vmax = -1;
    memset (F, 0, sizeof (*F));
    camde = render_distance (s, s->pos);
    fparams_make (&F->fp, s, camde);
    scene_basis (s, f, r, u);
    for (i = 0; i < 3; i++) {
        F->ro[i] = s->pos[i];
        F->fw[i] = f[i];
        F->rt[i] = r[i];
        F->up[i] = u[i];
    }
    F->tany = tan (s->fov * M_PI / 360);
    F->tanx = F->tany * j->w * j->aspect / j->h;
    F->pix = 2 * F->tany / j->h;
    F->bound = scene_bound (s);
    /* the torch is held a little below and to the right of the eye and
       points where you look; its reach is counted in distances to the
       nearest surface, so it throws as far in a great hall as in a crack a
       thousand times smaller */
    F->torch = s->torch;
    if (F->torch) {
        double reach = camde > 1e-9 ? camde : 1e-9;
        for (i = 0; i < 3; i++) {
            F->lamp[i] = s->pos[i] + (-u[i] * 0.3 + r[i] * 0.35) * reach;
            F->beam[i] = f[i];
        }
        F->lampr = 10 * reach;
    }
    F->w = j->w;
    F->h = j->h;
    F->q = j->q;
    switch (s->fractal) {
        case F_BULB:
            F->fudge = s->power > 8 ? 0.75f : 0.9f;
            F->tscale = 0.9f, F->tshift = -0.05f;
            break;
        case F_BOX:
            F->fudge = 0.85f;
            F->tscale = 0.55f, F->tshift = 0.1f;
            break;
        case F_MENGER:
            F->fudge = 1.0f;
            F->tscale = 1.0f, F->tshift = 0.2f;
            break;
        case F_JULIA:
            F->fudge = 0.9f;
            F->tscale = 0.6f, F->tshift = 0.2f;
            break;
        case F_SIERPINSKI:
            F->fudge = 0.95f;
            F->tscale = 1.0f, F->tshift = 0.12f;
            break;
        default:
            F->fudge = 0.8f;
            F->tscale = 1.0f, F->tshift = 0.1f;
    }
    F->tshift += s->palshift;
    for (i = 0; i < LUT; i++) {
        int R, G, B;
        float l;
        palettecolor (s->palette, (double) i / LUT, &R, &G, &B);
        F->lut[i][0] = srgb2lin (R);
        F->lut[i][1] = srgb2lin (G);
        F->lut[i][2] = srgb2lin (B);
        l = lum (F->lut[i]);
        if (l < dmin)
            dmin = l, memcpy (F->dark, F->lut[i], sizeof (F->dark));
        if (l > dmax)
            dmax = l, memcpy (F->bright, F->lut[i], sizeof (F->bright));
        {
            float *c = F->lut[i], mx = fmaxf (c[0], fmaxf (c[1], c[2])), mn = fminf (c[0], fminf (c[1], c[2]));
            if (mx - mn + 0.3f * mx > vmax)
                vmax = mx - mn + 0.3f * mx, memcpy (F->vivid, c, sizeof (F->vivid));
        }
    }
    /* the key light from above the left shoulder, the fill from the right
       and below: they turn with the camera, so whatever you look at is lit */
    for (i = 0; i < 3; i++) {
        F->key[i] = -0.7f * F->rt[i] + 0.7f * F->up[i] - 0.3f * F->fw[i];
        F->fill[i] = 0.7f * F->rt[i] - 0.25f * F->up[i] - 0.2f * F->fw[i];
    }
    norm3 (F->key);
    norm3 (F->fill);
    F->keyc[0] = 1.55f, F->keyc[1] = 1.38f, F->keyc[2] = 1.18f;
    F->fillc[0] = 0.22f, F->fillc[1] = 0.30f, F->fillc[2] = 0.45f;
    F->skyc[0] = 0.16f, F->skyc[1] = 0.19f, F->skyc[2] = 0.25f;
    F->halo = 75;
}

static float
de (const struct frame *F, const float *p, float *trap)
{
    return fractal_de (&F->fp, p, trap);
}

static void
palette_at (const struct frame *F, float t, float *c)
{
    float x = t * LUT;
    int i;
    float f;
    x -= floorf (x / LUT) * LUT;
    i = (int) x;
    f = x - i;
    if (i >= LUT)
        i = 0;
    c[0] = F->lut[i][0] + (F->lut[(i + 1) % LUT][0] - F->lut[i][0]) * f;
    c[1] = F->lut[i][1] + (F->lut[(i + 1) % LUT][1] - F->lut[i][1]) * f;
    c[2] = F->lut[i][2] + (F->lut[(i + 1) % LUT][2] - F->lut[i][2]) * f;
}

/* the background behind the fractal, in the direction rd */
static void
background (const struct frame *F, const float *rd, float sy, float *c)
{
    /* the palette's darkest colour, a little lighter towards the horizon
       and below, with a breath of its brightest */
    float v = 0.5f + 0.5f * rd[1];
    int i;
    (void) sy;
    for (i = 0; i < 3; i++)
        c[i] = F->dark[i] * (0.9f + 0.6f * (1 - v)) + F->bright[i] * (0.004f + 0.01f * (1 - v));
}

static float
smooth01 (float x)
{
    x = x < 0 ? 0 : x > 1 ? 1 : x;
    return x * x * (3 - 2 * x);
}

static float
softshadow (const struct frame *F, const float *p, const float *l, float mint, float maxt)
{
    float res = 1, t = mint, trap;
    int i;
    for (i = 0; i < 48 && t < maxt; i++) {
        float q[3], h;
        q[0] = p[0] + l[0] * t;
        q[1] = p[1] + l[1] * t;
        q[2] = p[2] + l[2] * t;
        h = de (F, q, &trap) * F->fudge;
        if (h < mint * 0.25f)
            return 0;
        if (10 * h / t < res)
            res = 10 * h / t;
        t += h < mint ? mint : h > maxt * 0.15f ? maxt * 0.15f : h;
    }
    return res < 0 ? 0 : res * res * (3 - 2 * res);
}

static float
occlusion (const struct frame *F, const float *p, const float *n, float scale, int samples)
{
    float occ = 0, sca = 1, trap;
    int i;
    for (i = 0; i < samples; i++) {
        float h = scale * (0.03f + 0.4f * i / (samples - 1)), q[3], d;
        q[0] = p[0] + n[0] * h;
        q[1] = p[1] + n[1] * h;
        q[2] = p[2] + n[2] * h;
        d = de (F, q, &trap);
        occ += (h - d) * sca;
        sca *= 0.8f;
    }
    occ = 1 - 2.2f * occ / scale;
    return occ < 0 ? 0 : occ > 1 ? 1 : occ;
}

/* The kernel: the colour (linear RGB, unclamped) of the sample at sx, sy
   in pixels from the top left. */
static void
shade_pixel (const struct frame *F, float sx, float sy, float *out)
{
    float rd[3], u, v, b, c, disc, t, t1, minang = 1e9f, trap = 0, d = 0;
    int i, hit = 0, steps = 0;
    u = (2 * sx / F->w - 1) * F->tanx;
    v = (1 - 2 * sy / F->h) * F->tany;
    for (i = 0; i < 3; i++)
        rd[i] = F->fw[i] + F->rt[i] * u + F->up[i] * v;
    norm3 (rd);
    /* only the part of the ray inside the bounding sphere is marched */
    b = F->ro[0] * rd[0] + F->ro[1] * rd[1] + F->ro[2] * rd[2];
    c = F->ro[0] * F->ro[0] + F->ro[1] * F->ro[1] + F->ro[2] * F->ro[2] - F->bound * F->bound;
    disc = b * b - c;
    if (disc < 0) {
        background (F, rd, sy, out);
        return;
    }
    disc = sqrtf (disc);
    t = -b - disc > 0 ? -b - disc : 0;
    t1 = -b + disc;
    for (steps = 0; steps < F->q.steps; steps++) {
        float p[3], eps;
        p[0] = F->ro[0] + rd[0] * t;
        p[1] = F->ro[1] + rd[1] * t;
        p[2] = F->ro[2] + rd[2] * t;
        d = de (F, p, &trap);
        eps = F->pix * F->q.detail * t;
        if (eps < 1e-6f)
            eps = 1e-6f;
        if (d < eps) {
            hit = 1;
            break;
        }
        if (t > 1e-6f && d / t < minang)
            minang = d / t;
        t += d * F->fudge;
        if (t > t1)
            break;
    }
    if (!hit && steps >= F->q.steps && d < F->pix * 8 * t)
        hit = 1;                /* out of steps right at the surface: a hit */
    if (!hit) {
        float g = F->q.glow ? expf (-minang * F->halo) : 0;
        background (F, rd, sy, out);
        for (i = 0; i < 3; i++)
            out[i] += F->vivid[i] * g * 0.5f + F->bright[i] * g * g * g * 0.25f;
        return;
    }
    {
        float p[3], n[3], h, eps = F->pix * F->q.detail * t, albedo[3], tr;
        float dif, sha = 1, fil, sky, ao = 1, spec, rim, hv[3], fog, ndl;
        static const float k[4][3] = { {1, -1, -1}, {-1, -1, 1}, {-1, 1, -1}, {1, 1, 1} };
        if (eps < 1e-6f)
            eps = 1e-6f;
        for (i = 0; i < 3; i++)
            p[i] = F->ro[i] + rd[i] * t;
        /* the normal: the estimate's gradient, from four points round p */
        h = eps * 0.5f;
        n[0] = n[1] = n[2] = 0;
        for (i = 0; i < 4; i++) {
            float q[3], e;
            q[0] = p[0] + k[i][0] * h;
            q[1] = p[1] + k[i][1] * h;
            q[2] = p[2] + k[i][2] * h;
            e = de (F, q, &tr);
            n[0] += k[i][0] * e;
            n[1] += k[i][1] * e;
            n[2] += k[i][2] * e;
        }
        norm3 (n);
        /* step back out of the surface before shadows and occlusion */
        for (i = 0; i < 3; i++)
            p[i] += n[i] * eps * 2;
        palette_at (F, trap * F->tscale + F->tshift, albedo);
        for (i = 0; i < 3; i++)
            albedo[i] = albedo[i] * 0.88f + F->vivid[i] * 0.12f;
        ndl = n[0] * F->key[0] + n[1] * F->key[1] + n[2] * F->key[2];
        dif = ndl > 0 ? ndl : 0;
        if (F->q.shadows && dif > 0)
            sha = softshadow (F, p, F->key, eps * 4, t * 1.2f + F->bound * 0.2f);
        if (F->q.ao)
            ao = occlusion (F, p, n, t * 0.22f, F->q.ao);
        fil = n[0] * F->fill[0] + n[1] * F->fill[1] + n[2] * F->fill[2];
        fil = fil > 0 ? fil : 0;
        sky = 0.5f + 0.5f * (n[0] * F->up[0] + n[1] * F->up[1] + n[2] * F->up[2]);
        for (i = 0; i < 3; i++)
            hv[i] = F->key[i] - rd[i];
        norm3 (hv);
        spec = n[0] * hv[0] + n[1] * hv[1] + n[2] * hv[2];
        spec = spec > 0 ? powf (spec, 40) * sha * dif : 0;
        rim = 1 + n[0] * rd[0] + n[1] * rd[1] + n[2] * rd[2];
        rim = rim > 0 ? rim * rim * rim : 0;
        /* fog: far surfaces sink into the background */
        fog = 1 - expf (-t / (F->bound * 2.2f));
        if (!F->q.fog)
            fog = 0;
        /* the torch: a cone of warm light where you look, bright in its
           middle and fading at its rim, dark outside it, with the shadows
           of what stands in the beam */
        float lamp[3] = { 0, 0, 0 };
        if (F->torch) {
            static const float lampc[3] = { 1.0f, 0.78f, 0.52f };
            /* the beam's core and rim, as cosines of half-angles: 8 and 16
               degrees, and a faint spill out to 26 */
            const float cin = 0.9903f, cout = 0.9613f, cspill = 0.8988f;
            float l[3], dl = 0, ll, att, hl[3], gl, ca, spot, sh = 1;
            for (i = 0; i < 3; i++) {
                l[i] = F->lamp[i] - p[i];
                dl += l[i] * l[i];
            }
            dl = sqrtf (dl);
            for (i = 0; i < 3; i++)
                l[i] /= dl > 1e-12f ? dl : 1e-12f;
            ca = -(l[0] * F->beam[0] + l[1] * F->beam[1] + l[2] * F->beam[2]);
            spot = ca <= cspill ? 0 : ca >= cin ? 1 : ca >= cout
                ? 0.12f + 0.88f * smooth01 ((ca - cout) / (cin - cout))
                : 0.12f * smooth01 ((ca - cspill) / (cout - cspill));
            ll = n[0] * l[0] + n[1] * l[1] + n[2] * l[2];
            if (spot > 0 && ll > 0) {
                att = dl / F->lampr;
                att = 1 / (1 + att * att);
                if (F->q.shadows)
                    sh = softshadow (F, p, l, eps * 4, dl * 0.98f);
                for (i = 0; i < 3; i++)
                    hl[i] = l[i] - rd[i];
                norm3 (hl);
                gl = n[0] * hl[0] + n[1] * hl[1] + n[2] * hl[2];
                gl = gl > 0 ? powf (gl, 30) : 0;
                for (i = 0; i < 3; i++)
                    lamp[i] = (albedo[i] * ll * 1.1f + gl * 0.2f) * lampc[i] * att * spot * sh;
            }
        }
        {
            float bg[3], cave = (float) steps / F->q.steps;
            background (F, rd, sy, bg);
            for (i = 0; i < 3; i++) {
                float col = albedo[i] * (F->keyc[i] * dif * sha + F->fillc[i] * fil * ao + F->skyc[i] * sky * ao + 0.04f * ao)
                    + F->keyc[i] * spec * 0.35f + albedo[i] * rim * ao * 0.45f;
                /* the glow in the crevices, where rays took many steps */
                if (F->q.glow)
                    col += F->bright[i] * cave * cave * 0.25f;
                if (F->torch)
                    col += lamp[i];
                out[i] = col * (1 - fog * 0.8f) + bg[i] * fog * 0.8f;
            }
        }
    }
}

/* ---- the worker threads --------------------------------------------------- */

#define MAXTHREADS 256
static pthread_t threads[MAXTHREADS];
static int nthreads;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER, done = PTHREAD_COND_INITIALIZER;
static struct job *current;
static struct frame frame;
static atomic_int nextrow, aborted;
static int generation, working, finished = 1;

static void
do_rows (struct job *j)
{
    float jx, jy;
    int y;
    if (j->sample == 0)
        jx = jy = 0.5f;
    else {
        /* the R2 sequence: samples spread evenly over the pixel */
        jx = fmodf (0.5f + j->sample * 0.7548776662f, 1);
        jy = fmodf (0.5f + j->sample * 0.5698402910f, 1);
    }
    while (!atomic_load (&aborted) && (y = atomic_fetch_add (&nextrow, 1)) < j->h) {
        float *o = j->accum + (size_t) y * j->w * 3;
        int x;
        for (x = 0; x < j->w; x++, o += 3) {
            float c[3];
            shade_pixel (&frame, x + jx, y + jy, c);
            if (j->sample == 0)
                o[0] = c[0], o[1] = c[1], o[2] = c[2];
            else
                o[0] += c[0], o[1] += c[1], o[2] += c[2];
        }
    }
}

static void *
worker (void *arg)
{
    int seen = 0;
    (void) arg;
#ifndef _WIN32
    {
        /* signals are for the main and input threads: a SIGWINCH taken
           here would never wake notcurses' input thread, and a resize
           would go unseen */
        sigset_t all;
        sigfillset (&all);
        pthread_sigmask (SIG_BLOCK, &all, NULL);
    }
#endif
    pthread_mutex_lock (&lock);
    for (;;) {
        struct job *j;
        while (generation == seen)
            pthread_cond_wait (&wake, &lock);
        seen = generation;
        j = current;
        working++;
        pthread_mutex_unlock (&lock);
        do_rows (j);
        pthread_mutex_lock (&lock);
        if (--working == 0 && seen == generation) {
            finished = 1;
            pthread_cond_broadcast (&done);
        }
    }
    return NULL;
}

static int
cpus (void)
{
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo (&si);
    return si.dwNumberOfProcessors;
#else
    long n = sysconf (_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int) n : 4;
#endif
}

int
render_init (int n)
{
    int i;
    if (n <= 0)
        n = cpus ();
    if (n > MAXTHREADS)
        n = MAXTHREADS;
    for (i = 0; i < n; i++)
        if (pthread_create (&threads[i], NULL, worker, NULL))
            break;
    nthreads = i;
    return nthreads;
}

int
render_threads (void)
{
    return nthreads;
}

void
render_start (struct job *j)
{
    /* the frame is shared with the threads: none may be working */
    render_abort ();
    pthread_mutex_lock (&lock);
    while (working)
        pthread_cond_wait (&done, &lock);
    frame_make (&frame, j);
    current = j;
    atomic_store (&nextrow, 0);
    atomic_store (&aborted, 0);
    finished = 0;
    generation++;
    pthread_cond_broadcast (&wake);
    pthread_mutex_unlock (&lock);
}

int
render_wait (int ms)
{
    int r;
    pthread_mutex_lock (&lock);
    if (!finished && ms != 0) {
        if (ms < 0) {
            while (!finished)
                pthread_cond_wait (&done, &lock);
        } else {
            struct timespec ts;
            clock_gettime (CLOCK_REALTIME, &ts);
            ts.tv_nsec += (long) ms * 1000000L;
            ts.tv_sec += ts.tv_nsec / 1000000000L;
            ts.tv_nsec %= 1000000000L;
            while (!finished)
                if (pthread_cond_timedwait (&done, &lock, &ts))
                    break;
        }
    }
    r = finished;
    pthread_mutex_unlock (&lock);
    return r;
}

int
render_busy (void)
{
    return !render_wait (0);
}

void
render_abort (void)
{
    atomic_store (&aborted, 1);
    render_wait (-1);
}

void
render_run (struct job *j)
{
    render_start (j);
    render_wait (-1);
}

double
render_distance (const struct scene *s, const double p[3])
{
    struct fparams fp;
    float q[3], trap, d;
    q[0] = p[0], q[1] = p[1], q[2] = p[2];
    fparams_make (&fp, s, 1);
    d = fractal_de (&fp, q, &trap);
    if (d < 0.05f) {
        fparams_make (&fp, s, d > 0 ? d : 1e-7);
        d = fractal_de (&fp, q, &trap);
    }
    return d;
}

/* ---- developing ----------------------------------------------------------- */

static unsigned char gamma_lut[4096];

void
render_develop (const float *accum, int n, int w, int h, unsigned char *rgba, int stride)
{
    int x, y;
    float k = 1.f / (n > 0 ? n : 1);
    if (!gamma_lut[4095]) {
        int i;
        for (i = 0; i < 4096; i++)
            gamma_lut[i] = (unsigned char) (255 * powf (i / 4095.f, 1 / 2.2f) + 0.5f);
    }
    for (y = 0; y < h; y++) {
        const float *in = accum + (size_t) y * w * 3;
        unsigned char *o = rgba + (size_t) y * stride;
        for (x = 0; x < w; x++, in += 3, o += 4) {
            int c;
            for (c = 0; c < 3; c++) {
                /* a filmic curve (Narkowicz's fit of ACES): highlights roll
                   off instead of clipping */
                float v = in[c] * k * 0.8f, m;
                if (v < 0)
                    v = 0;
                m = (v * (2.51f * v + 0.03f)) / (v * (2.43f * v + 0.59f) + 0.14f);
                if (m > 1)
                    m = 1;
                o[c] = gamma_lut[(int) (m * 4095)];
            }
            o[3] = 255;
        }
    }
}
