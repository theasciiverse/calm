/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * The command line: start the explorer (tui.c), or render a place to a
 * PNG without a terminal, or time the renderer.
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
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#else
#include <limits.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include "calm.h"
#include "tui.h"

/* what the explorer renders while you move, and once you stop */
struct quality quality_moving = { 90, 1.5f, 0, 0, 1, 1 };
struct quality quality_still = { 260, 0.75f, 1, 5, 1, 1 };

/* Started in the folder it is installed in (av starts titles there),
   Calm moves to your home folder, so the pictures you save are not lost
   when it is uninstalled. XaoS does the same. */
static void
leave_install_folder (void)
{
#ifdef _WIN32
    char exe[MAX_PATH], cwd[MAX_PATH], *sep;
    const char *home = getenv ("USERPROFILE");
    DWORD n = GetModuleFileNameA (NULL, exe, sizeof (exe));
    if (!home || !*home || n == 0 || n >= sizeof (exe) || !(sep = strrchr (exe, '\\')))
        return;
    *sep = 0;
    if (_getcwd (cwd, sizeof (cwd)) && !stricmp (cwd, exe))
        _chdir (home);
#else
    char exe[PATH_MAX], real[PATH_MAX], cwd[PATH_MAX], *sep;
    const char *home = getenv ("HOME");
#ifdef __APPLE__
    uint32_t size = sizeof (exe);
    if (_NSGetExecutablePath (exe, &size))
        return;
#else
    ssize_t n = readlink ("/proc/self/exe", exe, sizeof (exe) - 1);
    if (n <= 0)
        return;
    exe[n] = 0;
#endif
    if (!home || !*home || !realpath (exe, real) || !(sep = strrchr (real, '/')))
        return;
    *sep = 0;
    if (getcwd (cwd, sizeof (cwd)) && !strcmp (cwd, real[0] ? real : "/") && chdir (home) != 0)
        fprintf (stderr, "calm: could not move to %s\n", home);
#endif
}

static void
usage (FILE *f)
{
    fprintf (f,
             "Calm %s, a real-time 3D fractal explorer for the terminal\n"
             "\n"
             "  calm                      fly through the Mandelbulb\n"
             "  calm -fractal NAME        start in another: mandelbulb, mandelbox, menger,\n"
             "                            julia, sierpinski or kaleidoscope\n"
             "  calm -place PLACE         start at a place: a place file, or one of\n"
             "                            Places by its file name (heart, tunnel, ...)\n"
             "  calm -tour                start with the tour\n"
             "  calm -blitter NAME        how to draw: auto, pixel, octant, sextant,\n"
             "                            quadrant, half, braille or ascii\n"
             "\n"
             "Without a terminal:\n"
             "  calm -render PLACE [-basename NAME] [-size WxH] [-samples N]\n"
             "                            render a place to NAME.png (default: the\n"
             "                            place's name; 1280x720, 4 samples a pixel)\n"
             "  calm -places              list the places\n"
             "  calm -bench [-size WxH]   time the renderer, moving and still\n"
             "  calm -threads N           threads to render with (default: all cores)\n"
             "  calm -version\n", CALM_VERSION);
}

static double
now (void)
{
    struct timespec ts;
    clock_gettime (CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

/* a place by file name, built in or your own, or a place file; 0 if none */
static int
findplace (const char *what, struct scene *s, char *name, int namesize)
{
    int i;
    char *text;
    for (i = 0; i < nplaces; i++) {
        if (place_is (&places[i], what)) {
            *s = places[i].scene;
            snprintf (name, namesize, "%s", places[i].name);
            return 1;
        }
    }
    if ((i = fractal_bykey (what)) >= 0) {
        scene_home (s, i);
        snprintf (name, namesize, "%s", fractals[i].name);
        return 1;
    }
    if ((text = readfile (what))) {
        int ok = place_parse (text, s, name, namesize);
        free (text);
        return ok;
    }
    return 0;
}

static int
parsesize (const char *s, int *w, int *h)
{
    return sscanf (s, "%dx%d", w, h) == 2 && *w > 0 && *h > 0 && *w <= 16384 && *h <= 16384;
}

static int
render_png (const struct scene *s, const char *path, int w, int h, int samples)
{
    struct job j;
    unsigned char *rgba;
    int i, ok;
    double t0 = now ();
    memset (&j, 0, sizeof (j));
    j.scene = *s;
    j.q = quality_still;
    j.w = w;
    j.h = h;
    j.aspect = 1;
    j.accum = malloc ((size_t) w * h * 3 * sizeof (float));
    rgba = malloc ((size_t) w * h * 4);
    if (!j.accum || !rgba) {
        fprintf (stderr, "calm: not enough memory for %dx%d\n", w, h);
        return 0;
    }
    for (i = 0; i < samples; i++) {
        j.sample = i;
        render_run (&j);
    }
    render_develop (j.accum, samples, w, h, rgba, w * 4);
    ok = png_write (path, rgba, w, h);
    if (ok)
        printf ("%s: %dx%d, %d samples, %.2f s\n", path, w, h, samples, now () - t0);
    else
        fprintf (stderr, "calm: could not write %s\n", path);
    free (j.accum);
    free (rgba);
    return ok;
}

static void
bench_one (struct job *j, const char *name)
{
    double t, tm, ts;
    int k;
    j->q = quality_moving;
    render_run (j);             /* warm up */
    t = now ();
    for (k = 0; k < 3; k++)
        render_run (j);
    tm = (now () - t) / 3;
    j->q = quality_still;
    t = now ();
    render_run (j);
    ts = now () - t;
    printf ("%-30s %8.1f ms %8.1f ms\n", name, tm * 1000, ts * 1000);
}

/* the frame times the explorer would see, at the home of each fractal
   and at each built-in place: a moving frame, and one still sample (a
   still picture adds samples until it is smooth) */
static void
bench (int w, int h)
{
    int f;
    struct job j;
    memset (&j, 0, sizeof (j));
    j.w = w, j.h = h, j.aspect = 1;
    j.accum = malloc ((size_t) w * h * 3 * sizeof (float));
    printf ("%dx%d pixels, %d threads\n", w, h, render_threads ());
    printf ("%-30s %10s %10s\n", "", "moving", "still");
    for (f = 0; f < NFRACTALS; f++) {
        scene_home (&j.scene, f);
        bench_one (&j, fractals[f].name);
    }
    for (f = 0; f < nbuiltinplaces; f++) {
        j.scene = places[f].scene;
        bench_one (&j, places[f].name);
    }
    free (j.accum);
}

int
main (int argc, char **argv)
{
    const char *render = NULL, *basename = NULL, *place = NULL, *blitter = NULL;
    int w = 1280, h = 720, samples = 4, threads = 0, dobench = 0, list = 0, tour = 0;
    int fractal = 0, i;
    struct scene s;
    char name[96] = "";
    for (i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (a[0] == '-' && a[1] == '-')
            a++;
#define ARG(x) (!strcmp (a, x) && v && (i++, 1))
        if (ARG ("-render"))
            render = v;
        else if (ARG ("-basename") || ARG ("-o"))
            basename = v;
        else if (ARG ("-size")) {
            if (!parsesize (v, &w, &h)) {
                fprintf (stderr, "calm: -size wants WIDTHxHEIGHT, such as 1280x720\n");
                return 2;
            }
        } else if (ARG ("-samples"))
            samples = atoi (v) < 1 ? 1 : atoi (v) > 256 ? 256 : atoi (v);
        else if (ARG ("-threads"))
            threads = atoi (v);
        else if (ARG ("-place"))
            place = v;
        else if (ARG ("-blitter"))
            blitter = v;
        else if (ARG ("-fractal")) {
            if ((fractal = fractal_bykey (v)) < 0) {
                fprintf (stderr, "calm: no fractal called %s; try -help\n", v);
                return 2;
            }
        } else if (!strcmp (a, "-tour"))
            tour = 1;
        else if (!strcmp (a, "-bench"))
            dobench = 1;
        else if (!strcmp (a, "-places"))
            list = 1;
        else if (!strcmp (a, "-help") || !strcmp (a, "-h")) {
            usage (stdout);
            return 0;
        } else if (!strcmp (a, "-version")) {
            printf ("Calm %s\n", CALM_VERSION);
            return 0;
        } else {
            fprintf (stderr, "calm: %s: unknown option; calm -help lists them\n", argv[i]);
            return 2;
        }
    }
    leave_install_folder ();
    places_load ();
    if (list) {
        for (i = 0; i < nplaces; i++)
            printf ("%-18s %-24s %s\n", places[i].file, fractals[places[i].scene.fractal].name, places[i].name);
        return 0;
    }
    if (!render_init (threads)) {
        fprintf (stderr, "calm: could not start the render threads\n");
        return 1;
    }
    if (dobench) {
        bench (w, h);
        return 0;
    }
    scene_home (&s, fractal);
    if (render || place) {
        if (!findplace (render ? render : place, &s, name, sizeof (name))) {
            fprintf (stderr, "calm: %s: no such place\n", render ? render : place);
            return 1;
        }
    }
    if (render) {
        char path[1024];
        if (basename)
            snprintf (path, sizeof (path), "%s.png", basename);
        else {
            const char *b = strrchr (render, '/');
            char *dot;
            snprintf (path, sizeof (path), "%s", b ? b + 1 : render);
            if ((dot = strrchr (path, '.')))
                *dot = 0;
            strncat (path, ".png", sizeof (path) - strlen (path) - 1);
        }
        return render_png (&s, path, w, h, samples) ? 0 : 1;
    }
    return tui_main (&s, name, blitter, tour);
}
