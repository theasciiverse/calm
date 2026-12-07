/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * What the parts of Calm share: the scene (which fractal, where the camera
 * is, how it is coloured), the renderer's jobs, the palettes and places.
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
#ifndef CALM_H
#define CALM_H
#include <stdint.h>
#include <stdatomic.h>

#define CALM_VERSION "0.1.4"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ---- the fractals (fractals.c) ------------------------------------------ */

enum
{
    F_BULB,                     /* Mandelbulb */
    F_BOX,                      /* Mandelbox */
    F_MENGER,                   /* Menger sponge */
    F_JULIA,                    /* quaternion Julia set */
    F_SIERPINSKI,               /* Sierpinski tetrahedron, a kaleidoscopic IFS */
    F_KALEIDO,                  /* a kaleidoscopic IFS with rotations */
    NFRACTALS
};

struct fractalinfo
{
    const char *name;           /* as menus say it */
    const char *key;            /* as place files say it */
    const char *param;          /* what [ and ] morph, as the coordinates say it */
    double home[3];             /* where New starts: the camera, */
    double homeyaw, homepitch;  /* and where it looks */
    double bound;               /* everything is inside this sphere */
    int palette;                /* the palette it starts with */
};
extern const struct fractalinfo fractals[NFRACTALS];

/* everything a picture depends on */
struct scene
{
    int fractal;
    double pos[3];              /* the camera */
    double yaw, pitch;          /* where it looks, in radians: yaw 0 looks
                                   along -z, pitch up is positive */
    double fov;                 /* vertical field of view, degrees */
    double power;               /* Mandelbulb */
    double scale;               /* Mandelbox */
    double julia[4];            /* the quaternion Julia set's c */
    double angle;               /* Kaleidoscope: its twist, degrees */
    int palette;                /* a named palette */
    double palshift;            /* where on it the colouring starts */
    int lantern;                /* the explorer's lantern is lit */
};

void scene_home (struct scene *s, int fractal);
/* the radius of a sphere round the middle that holds all of the fractal */
double scene_bound (const struct scene *s);
/* the morphing parameter of the scene's fractal, as a number */
double scene_param (const struct scene *s);
void scene_setparam (struct scene *s, double v);
int fractal_bykey (const char *key);

/* the camera's frame: forward, right and up */
void scene_basis (const struct scene *s, double f[3], double r[3], double u[3]);

/* per-frame constants the distance estimate needs, from the scene */
struct fparams
{
    int fractal;
    int iters;
    float power;
    float scale;
    float julia[4];
    float rot1[9], rot2[9];     /* Kaleidoscope's rotations */
};
void fparams_make (struct fparams *fp, const struct scene *s, double camde);
/* the distance estimate at p: how far the surface is at least; *trap gets
   the orbit trap, 0 to about 1, for the colour */
float fractal_de (const struct fparams *fp, const float p[3], float *trap);

/* ---- the renderer (render.c) --------------------------------------------- */

struct quality
{
    int steps;                  /* most ray marching steps */
    float detail;               /* how close is a hit, in pixels */
    int shadows, ao, glow, fog;
};

extern struct quality quality_moving, quality_still;

struct job
{
    struct scene scene;
    struct quality q;
    int w, h;                   /* pixels to render */
    double aspect;              /* a pixel's width over its height */
    int sample;                 /* 0, then 1, 2 ...: where in the pixel */
    float *accum;               /* w * h * 3: each sample is added in */
    int nsamples;               /* how many are in accum, done by the caller */
};

int render_init (int threads);
int render_threads (void);
/* starts the job on the worker threads and returns at once */
void render_start (struct job *j);
/* 1 once the job is done (or aborted); waits up to ms milliseconds */
int render_wait (int ms);
void render_abort (void);
int render_busy (void);
/* the job, done at once on all threads */
void render_run (struct job *j);
/* how far the surface is from a point of the scene */
double render_distance (const struct scene *s, const double p[3]);

/* accum (divided by n samples) to 8-bit RGBA, tone mapped */
void render_develop (const float *accum, int n, int w, int h, unsigned char *rgba, int stride);

/* ---- palettes (palette.c) ------------------------------------------------- */

#define NPALETTES 9
extern const char *const palettenames[NPALETTES + 1];
extern const char *const palettekeys[NPALETTES + 1];
void palettecolor (int n, double t, int *r, int *g, int *b);
int palette_bykey (const char *key);

/* ---- places (place.c) ----------------------------------------------------- */

struct place
{
    char file[64];
    char name[96];
    struct scene scene;
};
/* a place file's text into s and its name; 0 if it is no place */
int place_parse (const char *text, struct scene *s, char *name, int namesize);
/* the scene as a place file */
int place_write (const char *path, const struct scene *s, const char *name);
int place_is (const struct place *p, const char *what);
extern struct place *places;
extern int nplaces;
extern int nbuiltinplaces;    /* the first ones; the rest are your own */
const char *place_userdir (int make);
void places_load (void);
char *readfile (const char *path);

/* ---- images (png.c) ------------------------------------------------------- */

int png_write (const char *path, const unsigned char *rgba, int w, int h);

/* ---- the help text (help.c) ----------------------------------------------- */

extern const char helptext[];

#endif
