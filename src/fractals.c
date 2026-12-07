/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * The fractals, each as a distance estimate: from any point, a distance
 * the surface is at least as far as. The ray marcher (render.c) steps
 * along each ray by that much until it is close enough to call it a hit.
 *
 * Each estimate also gives an orbit trap, a number from the iteration
 * (how close the orbit came to the origin, or which level of the sponge
 * carved a face), which picks the colour from the palette.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */
#include <math.h>
#include <string.h>
#include "calm.h"

const struct fractalinfo fractals[NFRACTALS] = {
    {"Mandelbulb", "mandelbulb", "power", {0.0, 0.75, 2.45}, 0, 0, 1.3, 0},
    {"Mandelbox", "mandelbox", "scale", {3.6, 3.0, 5.4}, 0, 0, 7.0, 3},
    {"Menger sponge", "menger", NULL, {2.3, 1.55, 2.9}, 0, 0, 1.8, 4},
    {"Quaternion Julia", "julia", "c", {0.0, 0.5, 2.6}, 0, 0, 2.0, 2},
    {"Sierpinski tetrahedron", "sierpinski", "scale", {3.3, 0.9, -0.9}, 0, 0, 1.9, 6},
    {"Kaleidoscope", "kaleidoscope", "twist", {0.0, 1.6, 3.6}, 0, 0, 2.4, 1},
};

int
fractal_bykey (const char *key)
{
    int i;
    for (i = 0; i < NFRACTALS; i++)
        if (!strcmp (key, fractals[i].key))
            return i;
    return -1;
}

void
scene_basis (const struct scene *s, double f[3], double r[3], double u[3])
{
    double cy = cos (s->yaw), sy = sin (s->yaw), cp = cos (s->pitch), sp = sin (s->pitch);
    f[0] = -sy * cp;
    f[1] = sp;
    f[2] = -cy * cp;
    r[0] = cy;
    r[1] = 0;
    r[2] = -sy;
    /* up = right x forward */
    u[0] = r[1] * f[2] - r[2] * f[1];
    u[1] = r[2] * f[0] - r[0] * f[2];
    u[2] = r[0] * f[1] - r[1] * f[0];
}

void
scene_home (struct scene *s, int fractal)
{
    const struct fractalinfo *fi;
    double d[3], len;
    if (fractal < 0 || fractal >= NFRACTALS)
        fractal = 0;
    fi = &fractals[fractal];
    memset (s, 0, sizeof (*s));
    s->fractal = fractal;
    memcpy (s->pos, fi->home, sizeof (s->pos));
    /* look at the middle */
    len = sqrt (s->pos[0] * s->pos[0] + s->pos[1] * s->pos[1] + s->pos[2] * s->pos[2]);
    d[0] = -s->pos[0] / len;
    d[1] = -s->pos[1] / len;
    d[2] = -s->pos[2] / len;
    s->yaw = atan2 (-d[0], -d[2]);
    s->pitch = asin (d[1]);
    s->fov = 55;
    s->power = 8;
    s->scale = -1.5;
    s->julia[0] = -0.2;
    s->julia[1] = 0.6;
    s->julia[2] = 0.2;
    s->julia[3] = 0.2;
    s->angle = 0;
    if (fractal == F_SIERPINSKI)
        s->scale = 2;
    if (fractal == F_KALEIDO)
        s->angle = 18;
    s->palette = fi->palette;
    s->palshift = 0;
}

double
scene_bound (const struct scene *s)
{
    /* lower powers make a bigger bulb, a Mandelbox of another scale is
       another size */
    if (s->fractal == F_BULB && s->power < 6)
        return s->power < 3.5 ? 2.0 : 1.6;
    if (s->fractal == F_BOX) {
        double a = fabs (s->scale);
        /* a cube of half side 2 (s + 1) / (s - 1), and its corners */
        if (s->scale > 1.05)
            return 1.75 * 2 * (a + 1) / (a - 1) < 30 ? 1.75 * 2 * (a + 1) / (a - 1) : 30;
        return 7;
    }
    if (s->fractal == F_SIERPINSKI && s->scale < 2)
        return 2.6;
    return fractals[s->fractal].bound;
}

double
scene_param (const struct scene *s)
{
    switch (s->fractal) {
        case F_BULB:
            return s->power;
        case F_BOX:
        case F_SIERPINSKI:
            return s->scale;
        case F_JULIA:
            return atan2 (s->julia[1], s->julia[0]) * 180 / M_PI;
        case F_KALEIDO:
            return s->angle;
    }
    return 0;
}

void
scene_setparam (struct scene *s, double v)
{
    switch (s->fractal) {
        case F_BULB:
            s->power = v < 1.5 ? 1.5 : v > 24 ? 24 : v;
            break;
        case F_BOX:
            s->scale = v < -4 ? -4 : v > 4 ? 4 : v;
            break;
        case F_SIERPINSKI:
            s->scale = v < 1.4 ? 1.4 : v > 3 ? 3 : v;
            break;
        case F_JULIA:
            {
                double r = sqrt (s->julia[0] * s->julia[0] + s->julia[1] * s->julia[1]);
                s->julia[0] = r * cos (v * M_PI / 180);
                s->julia[1] = r * sin (v * M_PI / 180);
            }
            break;
        case F_KALEIDO:
            /* past about 60 degrees it falls apart into dust */
            s->angle = v < -60 ? -60 : v > 60 ? 60 : v;
            break;
    }
}

/* a rotation by a about the axis (x, y, z) */
static void
rotation (float *m, double a, double x, double y, double z)
{
    double l = sqrt (x * x + y * y + z * z), c = cos (a), s = sin (a), t = 1 - c;
    x /= l, y /= l, z /= l;
    m[0] = t * x * x + c;
    m[1] = t * x * y - s * z;
    m[2] = t * x * z + s * y;
    m[3] = t * x * y + s * z;
    m[4] = t * y * y + c;
    m[5] = t * y * z - s * x;
    m[6] = t * x * z - s * y;
    m[7] = t * y * z + s * x;
    m[8] = t * z * z + c;
}

static int
clampi (double v, int lo, int hi)
{
    int i = (int) v;
    return i < lo ? lo : i > hi ? hi : i;
}

void
fparams_make (struct fparams *fp, const struct scene *s, double camde)
{
    /* how many levels of detail the camera is close enough to see */
    double depth = camde > 1e-7 ? -log (camde) : 16;
    memset (fp, 0, sizeof (*fp));
    fp->fractal = s->fractal;
    fp->power = s->power;
    fp->scale = s->scale;
    fp->julia[0] = s->julia[0];
    fp->julia[1] = s->julia[1];
    fp->julia[2] = s->julia[2];
    fp->julia[3] = s->julia[3];
    switch (s->fractal) {
        case F_BULB:
            fp->iters = clampi (9 + depth * 0.8, 9, 24);
            break;
        case F_BOX:
            fp->iters = clampi (13 + depth * 0.6, 13, 30);
            break;
        case F_MENGER:
            fp->iters = clampi (5.5 + depth / log (3.0), 5, 15);
            break;
        case F_JULIA:
            fp->iters = clampi (11 + depth * 0.8, 11, 28);
            break;
        case F_SIERPINSKI:
            fp->iters = clampi (11 + depth / log (fabs (s->scale) > 1.01 ? fabs (s->scale) : 1.01), 11, 40);
            /* stood on a face: the corner at (1, 1, 1) turned to point up */
            rotation (fp->rot1, -acos (1 / sqrt (3.0)), -1, 0, 1);
            break;
        case F_KALEIDO:
            fp->iters = clampi (6 + depth / log (3.0), 6, 16);
            rotation (fp->rot1, s->angle * M_PI / 180, 1, 0.4, 0.2);
            rotation (fp->rot2, s->angle * 0.6 * M_PI / 180, 0.1, 0.3, 1);
            break;
    }
}

/* ---- the estimates -------------------------------------------------------- */

#define LEN3(x, y, z) sqrtf ((x) * (x) + (y) * (y) + (z) * (z))

/* The Mandelbulb: z -> z^n + c in spherical coordinates (White and
   Nylander's formula), n the power; the derivative dr gives the distance. */
static float
de_bulb (const struct fparams *fp, const float *p, float *trap)
{
    /* the bulb's axis is y here, so it stands upright */
    float x = p[0], y = p[2], z = p[1], dr = 1, r = LEN3 (x, y, z), n = fp->power;
    float tr = 1e9f, tw = 1e9f;
    int i;
    for (i = 0; i < fp->iters && r < 2.f; i++) {
        float theta = acosf (z / r) * n, phi = atan2f (y, x) * n;
        float rn1 = powf (r, n - 1), zr = rn1 * r, st = sinf (theta);
        dr = rn1 * n * dr + 1;
        x = zr * st * cosf (phi) + p[0];
        y = zr * st * sinf (phi) + p[2];
        z = zr * cosf (theta) + p[1];
        r = LEN3 (x, y, z);
        if (r < tr)
            tr = r;
        if (fabsf (z) < tw)
            tw = fabsf (z);
    }
    *trap = 0.65f * tr + 0.35f * tw;
    if (r < 1e-6f)
        return 0;
    return 0.5f * logf (r) * r / dr;
}

/* The Mandelbox (Tom Lowe): fold the box, fold the ball, scale and add. */
static float
de_box (const struct fparams *fp, const float *p, float *trap)
{
    const float minr2 = 0.25f, fixedr2 = 1.0f, s = fp->scale;
    float x = p[0], y = p[1], z = p[2], dr = 1, tr = 1e9f;
    int i;
    for (i = 0; i < fp->iters; i++) {
        float r2;
        x = x > 1 ? 2 - x : x < -1 ? -2 - x : x;
        y = y > 1 ? 2 - y : y < -1 ? -2 - y : y;
        z = z > 1 ? 2 - z : z < -1 ? -2 - z : z;
        r2 = x * x + y * y + z * z;
        if (r2 < minr2) {
            float f = fixedr2 / minr2;
            x *= f, y *= f, z *= f, dr *= f;
        } else if (r2 < fixedr2) {
            float f = fixedr2 / r2;
            x *= f, y *= f, z *= f, dr *= f;
        }
        if (r2 < tr)
            tr = r2;
        x = x * s + p[0];
        y = y * s + p[1];
        z = z * s + p[2];
        dr = dr * fabsf (s) + 1;
        if (x * x + y * y + z * z > 1e4f)
            break;
    }
    *trap = sqrtf (tr);
    return LEN3 (x, y, z) / fabsf (dr);
}

/* The Menger sponge, exactly (Inigo Quilez's way): a cube, and at each
   level the cross that carves it, three times smaller each time. */
static float
de_menger (const struct fparams *fp, const float *p, float *trap)
{
    float qx = fabsf (p[0]) - 1, qy = fabsf (p[1]) - 1, qz = fabsf (p[2]) - 1;
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0, oz = qz > 0 ? qz : 0;
    float in = qx > qy ? (qx > qz ? qx : qz) : (qy > qz ? qy : qz);
    float d = LEN3 (ox, oy, oz) + (in < 0 ? in : 0), s = 1;
    int m, level = 0;
    for (m = 0; m < fp->iters; m++) {
        float a[3], r[3], da, db, dc, c;
        int k;
        for (k = 0; k < 3; k++) {
            float v = p[k] * s;
            a[k] = v - 2 * floorf (v * 0.5f) - 1;
        }
        s *= 3;
        for (k = 0; k < 3; k++)
            r[k] = fabsf (1 - 3 * fabsf (a[k]));
        da = r[0] > r[1] ? r[0] : r[1];
        db = r[1] > r[2] ? r[1] : r[2];
        dc = r[2] > r[0] ? r[2] : r[0];
        c = ((da < db ? (da < dc ? da : dc) : (db < dc ? db : dc)) - 1) / s;
        if (c > d) {
            d = c;
            level = m + 1;
        }
    }
    /* the level that carved the face */
    *trap = level * 0.09f;
    return d;
}

/* The quaternion Julia set: z -> z^2 + c with z and c quaternions, cut
   through at w = 0 */
static float
de_julia (const struct fparams *fp, const float *p, float *trap)
{
    float a = p[0], b = p[1], c = p[2], d = 0, md2 = 1, m2 = a * a + b * b + c * c, tr = 1e9f;
    int i;
    for (i = 0; i < fp->iters; i++) {
        float na, nb, nc, nd;
        md2 *= 4 * m2;
        na = a * a - b * b - c * c - d * d + fp->julia[0];
        nb = 2 * a * b + fp->julia[1];
        nc = 2 * a * c + fp->julia[2];
        nd = 2 * a * d + fp->julia[3];
        a = na, b = nb, c = nc, d = nd;
        m2 = a * a + b * b + c * c + d * d;
        if (m2 < tr)
            tr = m2;
        if (m2 > 256)
            break;
    }
    *trap = sqrtf (sqrtf (tr));
    return 0.25f * sqrtf (m2 / md2) * logf (m2);
}

static void
rot (const float *m, float *x, float *y, float *z)
{
    float a = m[0] * *x + m[1] * *y + m[2] * *z;
    float b = m[3] * *x + m[4] * *y + m[5] * *z;
    float c = m[6] * *x + m[7] * *y + m[8] * *z;
    *x = a, *y = b, *z = c;
}

/* The Sierpinski tetrahedron as a kaleidoscopic IFS (Knighty): fold
   space onto one corner of the tetrahedron, scale it up, again. */
static float
de_sierpinski (const struct fparams *fp, const float *p, float *trap)
{
    float x = p[0], y = p[1], z = p[2], s = fp->scale, k = 1, tr = 1e9f;
    int n;
    rot (fp->rot1, &x, &y, &z);
    for (n = 0; n < fp->iters; n++) {
        float t, r2;
        if (x + y < 0)
            t = -y, y = -x, x = t;
        if (x + z < 0)
            t = -z, z = -x, x = t;
        if (y + z < 0)
            t = -z, z = -y, y = t;
        x = x * s - (s - 1);
        y = y * s - (s - 1);
        z = z * s - (s - 1);
        k *= s;
        r2 = x * x + y * y + z * z;
        if (n < 6 && r2 < tr)
            tr = r2;
        if (r2 > 1e6f)
            break;
    }
    *trap = sqrtf (tr) * 0.25f;
    return (LEN3 (x, y, z) - 1.2f) / k;
}

/* A kaleidoscopic IFS of the Menger kind with a twist before and after
   each fold: crystals, temples and coral as the twist turns. */
static float
de_kaleido (const struct fparams *fp, const float *p, float *trap)
{
    float x = p[0], y = p[1], z = p[2], k = 1, tr = 1e9f;
    const float s = 3, ox = 1, oy = 1, oz = 1;
    int n;
    for (n = 0; n < fp->iters; n++) {
        float t, r2;
        rot (fp->rot1, &x, &y, &z);
        x = fabsf (x), y = fabsf (y), z = fabsf (z);
        if (x < y)
            t = x, x = y, y = t;
        if (x < z)
            t = x, x = z, z = t;
        if (y < z)
            t = y, y = z, z = t;
        rot (fp->rot2, &x, &y, &z);
        x = s * x - ox * (s - 1);
        y = s * y - oy * (s - 1);
        z = s * z;
        if (z > 0.5f * oz * (s - 1))
            z -= oz * (s - 1);
        k *= s;
        r2 = x * x + y * y + z * z;
        if (n < 4 && r2 < tr)
            tr = r2;
    }
    *trap = sqrtf (tr) * 0.3f;
    {
        float ax = fabsf (x) - 1, ay = fabsf (y) - 1, az = fabsf (z) - 1;
        float m = ax > ay ? (ax > az ? ax : az) : (ay > az ? ay : az);
        return m / k;
    }
}

float
fractal_de (const struct fparams *fp, const float p[3], float *trap)
{
    switch (fp->fractal) {
        case F_BULB:
            return de_bulb (fp, p, trap);
        case F_BOX:
            return de_box (fp, p, trap);
        case F_MENGER:
            return de_menger (fp, p, trap);
        case F_JULIA:
            return de_julia (fp, p, trap);
        case F_SIERPINSKI:
            return de_sierpinski (fp, p, trap);
        default:
            return de_kaleido (fp, p, trap);
    }
}
