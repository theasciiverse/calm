/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * The menus, dialogs, file picker and help: XaoS's, from the Notcurses
 * driver of the Asciiverse XaoS (src/ui/ui-drv/nc/nc_gui.c), so the
 * sisters look and work alike. Changed for Calm: the menus come from
 * menu.c instead of XaoS's xmenu, the help from the compiled-in text, and
 * help links to places (*.cpl) fly there.
 *
 * In XaoS: a menu bar with
 * dropdowns and submenus, dialog boxes with fields and buttons, a file
 * picker and a help viewer with links, all drawn on a notcurses plane above
 * the picture, so nothing is ever drawn into the fractal itself. Keyboard
 * and mouse both work everywhere.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include <dirent.h>
#include <limits.h>
#include <unistd.h>
#include <sys/stat.h>
#include <notcurses/notcurses.h>
#include "calm.h"
#include "menu.h"
#include "xshl.h"
#include "gui.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* paths in the file picker: Windows takes either slash, starts absolute
   paths with a drive letter, has _fullpath for realpath and USERPROFILE
   for HOME */
#ifdef _WIN32
#define realpath(path, resolved) _fullpath ((resolved), (path), PATH_MAX)
#define HOMEVAR "USERPROFILE"
#define ISSEP(c) ((c) == '/' || (c) == '\\')
#define ISABS(p) (ISSEP ((p)[0]) || ((p)[0] && (p)[1] == ':'))
#else
#define HOMEVAR "HOME"
#define ISSEP(c) ((c) == '/')
#define ISABS(p) ((p)[0] == '/')
#endif

static const char *
lastsep (const char *p)
{
    const char *s = NULL;
    for (; *p; p++)
        if (ISSEP (*p))
            s = p;
    return s;
}

/* colours: a dark slate panel with amber accents */
#define C_BAR 0x262a38
#define C_PANEL 0x181a24
#define C_BORDER 0x5c6480
#define C_TEXT 0xdcdee8
#define C_DIM 0x80869a
#define C_ACCENT 0xffc45c
#define C_SELBG 0xffb040
#define C_SELFG 0x14161e
#define C_FIELD 0x0b0c12
#define C_FIELDF 0x2c3248
#define C_BUTTON 0x353b52
#define C_LINK 0x78c4ff
#define C_MONO 0xa8dca0
#define C_RED 0xff7a64
#define C_HINT 0x10121a

#define SUBMENU_MS 180          /* pointer rests on a submenu item: it opens */
#define DOUBLECLICK_MS 400

static struct notcurses *nc;
static struct ncplane *pl;
static int prows, pcols;
static int dirty;
static int utf8;
static struct uih_context *uihc;
static int lastcol = -1, lastrow = -1;  /* the pointer, in cells */

struct glyphs
{
    const char *h, *v, *tl, *tr, *bl, *br, *lt, *rt;
    const char *radio, *check, *sub, *ell, *up, *down, *thumb, *track, *drop, *browse;
    const char *updown, *arrows, *left;
};
static const struct glyphs gutf8 = {
    "─", "│", "╭", "╮", "╰", "╯", "├", "┤",
    "●", "✓", "▸", "…", "▲", "▼", "█", "│", "▾", "Browse",
    "↑↓", "↑↓←→", "←"
};
static const struct glyphs gascii = {
    "-", "|", "+", "+", "+", "+", "+", "+",
    "*", "x", ">", "...", "^", "v", "#", ":", "v", "Browse",
    "Up/Down", "Arrows", "Left"
};
static const struct glyphs *G = &gascii;

static long
now_ms (void)
{
    struct timespec ts;
    clock_gettime (CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000;
}

/* ---- UTF-8 strings ---------------------------------------------------- */

static int
ulen (const char *s)
{
    int n = 0;
    for (; *s; s++)
        if ((*s & 0xc0) != 0x80)
            n++;
    return n;
}

/* the byte offset of column n of s (or its end) */
static int
ubytes (const char *s, int n)
{
    int i = 0;
    while (s[i] && n > 0) {
        i++;
        while ((s[i] & 0xc0) == 0x80)
            i++;
        n--;
    }
    return i;
}

static int
uprev (const char *s, int i)
{
    if (i <= 0)
        return 0;
    i--;
    while (i > 0 && (s[i] & 0xc0) == 0x80)
        i--;
    return i;
}

static int
unext (const char *s, int i)
{
    if (!s[i])
        return i;
    i++;
    while ((s[i] & 0xc0) == 0x80)
        i++;
    return i;
}

static int
ucols (const char *s, int from, int to)
{
    int n = 0;
    for (; from < to && s[from]; from++)
        if ((s[from] & 0xc0) != 0x80)
            n++;
    return n;
}

static int
utf8_encode (uint32_t c, char *o)
{
    if (c < 0x80)
        return o[0] = c, 1;
    if (c < 0x800)
        return o[0] = 0xc0 | (c >> 6), o[1] = 0x80 | (c & 0x3f), 2;
    if (c < 0x10000)
        return o[0] = 0xe0 | (c >> 12), o[1] = 0x80 | ((c >> 6) & 0x3f), o[2] = 0x80 | (c & 0x3f), 3;
    return o[0] = 0xf0 | (c >> 18), o[1] = 0x80 | ((c >> 12) & 0x3f), o[2] = 0x80 | ((c >> 6) & 0x3f), o[3] = 0x80 | (c & 0x3f), 4;
}

/* ---- drawing ---------------------------------------------------------- */

static void
setc (uint32_t fg, uint32_t bg, unsigned style)
{
    ncplane_set_fg_rgb (pl, fg);
    ncplane_set_bg_rgb (pl, bg);
    ncplane_set_styles (pl, style);
}

static void
fill (int y, int x, int h, int w, uint32_t bg)
{
    int i, j;
    setc (C_TEXT, bg, NCSTYLE_NONE);
    for (i = y; i < y + h; i++)
        for (j = x; j < x + w; j++)
            if (i >= 0 && i < prows && j >= 0 && j < pcols)
                ncplane_putchar_yx (pl, i, j, ' ');
}

/* at most maxw columns of s at y, x in the current colours; the columns
   written are returned */
static int
put (int y, int x, const char *s, int maxw)
{
    int n, b;
    if (y < 0 || y >= prows || x >= pcols || maxw <= 0)
        return 0;
    while (x < 0 && *s) {
        s += unext (s, 0);
        x++, maxw--;
    }
    if (maxw > pcols - x)
        maxw = pcols - x;
    n = ulen (s);
    if (n > maxw)
        n = maxw;
    b = ubytes (s, n);
    if (b)
        ncplane_putnstr_yx (pl, y, x, b, s);
    return n;
}

static void
putg (int y, int x, const char *g)
{
    if (y >= 0 && y < prows && x >= 0 && x < pcols)
        ncplane_putstr_yx (pl, y, x, g);
}

static uint32_t
darken (uint32_t c, int num, int den)
{
    unsigned r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    return ((r * num / den) << 16) | ((g * num / den) << 8) | (b * num / den);
}

/* one cell of a drop shadow: whatever is there, darker; over the picture,
   the picture's colour there, darker */
static void
shade (int y, int x)
{
    uint16_t sm;
    uint64_t ch;
    char *egc;
    if (y < 0 || y >= prows || x < 0 || x >= pcols)
        return;
    egc = ncplane_at_yx (pl, y, x, &sm, &ch);
    if (egc && !ncchannels_bg_default_p (ch) && ncchannels_bg_alpha (ch) == NCALPHA_OPAQUE) {
        setc (darken (ncchannels_fg_rgb (ch), 2, 5), darken (ncchannels_bg_rgb (ch), 2, 5), sm);
        ncplane_putegc_yx (pl, y, x, egc[0] ? egc : " ", NULL);
    } else if (nc_picture_pixels ()) {
        /* over pixel graphics a cell can not be seen through: an even
           shadow is crisper than a mosaic of the picture's colours */
        setc (C_TEXT, 0x0a0b10, NCSTYLE_NONE);
        ncplane_putchar_yx (pl, y, x, ' ');
    } else {
        unsigned r, g, b;
        nc_picture_rgb (x, y, &r, &g, &b);
        setc (C_TEXT, ((r * 3 / 10) << 16) | ((g * 3 / 10) << 8) | (b * 3 / 10), NCSTYLE_NONE);
        ncplane_putchar_yx (pl, y, x, ' ');
    }
    free (egc);
}

static void
shadow (int y, int x, int h, int w)
{
    int i;
    for (i = y + 1; i <= y + h; i++)
        shade (i, x + w);
    for (i = x + 1; i < x + w; i++)
        shade (y + h, i);
}

static void
box (int y, int x, int h, int w, const char *title)
{
    int i;
    shadow (y, x, h, w);
    fill (y, x, h, w, C_PANEL);
    setc (C_BORDER, C_PANEL, NCSTYLE_NONE);
    for (i = x + 1; i < x + w - 1; i++)
        putg (y, i, G->h), putg (y + h - 1, i, G->h);
    for (i = y + 1; i < y + h - 1; i++)
        putg (i, x, G->v), putg (i, x + w - 1, G->v);
    putg (y, x, G->tl);
    putg (y, x + w - 1, G->tr);
    putg (y + h - 1, x, G->bl);
    putg (y + h - 1, x + w - 1, G->br);
    if (title && *title && w > 6) {
        setc (C_ACCENT, C_PANEL, NCSTYLE_BOLD);
        put (y, x + 2, " ", 1);
        i = put (y, x + 3, title, w - 6);
        put (y, x + 3 + i, " ", 1);
    }
}

/* a key hint along the bottom row */
static void
hint (const char *s)
{
    int w = ulen (s) + 2, x;
    if (prows < 12 || w > pcols)
        return;
    x = (pcols - w) / 2;
    fill (prows - 1, x, 1, w, C_HINT);
    setc (C_DIM, C_HINT, NCSTYLE_NONE);
    put (prows - 1, x + 1, s, w - 2);
}

static void
button (int y, int x, const char *label, int focused, int isdefault)
{
    char b[64];
    snprintf (b, sizeof (b), " %s ", label);
    if (focused)
        setc (C_SELFG, C_SELBG, NCSTYLE_BOLD);
    else
        setc (isdefault ? 0xffffff : C_TEXT, C_BUTTON, isdefault ? NCSTYLE_BOLD : NCSTYLE_NONE);
    put (y, x, b, 60);
}

/* ---- menus ------------------------------------------------------------- */

#define MAXITEMS 160
#define MAXLEVELS 10
#define MAXTITLES 16

struct level
{
    const char *name;
    int sel, top;
    int popup;                  /* not under the menu bar */
    int ax, ay;                 /* where it was opened (popups) */
    int pitem;                  /* the item of the level above that opened it */
    /* layout, worked out by layout_menus */
    int x, y, w, h, vis, n;
    int namew, keyw, hassub;
    int strip;                  /* columns for palette previews */
};
static struct level lv[MAXLEVELS];

/* Named palettes (Palette, Named palettes) show their gradient beside the
   name, one trip round its loop in STRIPW cells. */
#define STRIPW 16
static int
palette_item (const menuitem * it)
{
    return it->shortname && !strncmp (it->shortname, "npalette", 8) && it->shortname[8] >= '0' && it->shortname[8] <= '9' ? atoi (it->shortname + 8) : -1;
}
static int nlv;
static const char *rootname = "root";
#define BAR_HIDDEN 0            /* no menu open */
#define BAR_ACTIVE 2            /* a dropdown is or was open */
static int barmode;
static int baron = 1;           /* the bar stays on the top row; kept for
                                   the session, across driver changes */
#define BARSHOWN (baron || barmode != BAR_HIDDEN)
static int barsel = -1;
static int ntitles;
static int tx[MAXTITLES], tw[MAXTITLES];
static const menuitem *titles[MAXTITLES];
static long sub_at;             /* when a hovered submenu opens */
static int sub_level, sub_item;
static int pressed_on_bar;      /* the press that opened a dropdown */

/* a menu's items; separators only between items, one at a time */
static int
getitems (const char *name, const menuitem ** out)
{
    int n = 0, i;
    const menuitem *it;
    for (i = 0; n < MAXITEMS && (it = menu_item (name, i)) != NULL; i++) {
        if (it->type == MENU_SEPARATOR && (!n || out[n - 1]->type == MENU_SEPARATOR))
            continue;
        out[n++] = it;
    }
    if (n && out[n - 1]->type == MENU_SEPARATOR)
        n--;
    return n;
}

static int
selectable (const menuitem * it)
{
    return it && it->type != MENU_SEPARATOR;
}

static int
hasdialog (const menuitem * it)
{
    return it->type == MENU_DIALOG || it->type == MENU_CUSTOMDIALOG;
}

/* a key of one character, shown beside the item: XaoS's shortcut for it,
   which chooses it in the open menu as well */
static int
onekey (const menuitem * it)
{
    return it->key && it->key[0] && !it->key[1] ? (unsigned char) it->key[0] : 0;
}

/* the underlined letter of each item without such a key: its first letter
   or digit that neither a key nor an item before it has taken; -1 for
   none */
static void
mnemonics (const menuitem ** items, int n, int *mn, int keys)
{
    char used[256];
    int i, j;
    memset (used, 0, sizeof (used));
    for (i = 0; i < n && keys; i++)
        if (selectable (items[i]) && onekey (items[i]) < 128)
            used[tolower (onekey (items[i]))] = 1;
    for (i = 0; i < n; i++) {
        mn[i] = -1;
        if (!selectable (items[i]) || (keys && onekey (items[i])))
            continue;
        for (j = 0; items[i]->name[j]; j++) {
            unsigned char c = tolower ((unsigned char) items[i]->name[j]);
            if (c < 128 && isalnum (c) && !used[c]) {
                used[c] = 1;
                mn[i] = j;
                break;
            }
        }
    }
}

static void
layout_bar (void)
{
    const menuitem *items[MAXITEMS];
    int n = getitems (rootname, items), i, x = 1;
    ntitles = 0;
    for (i = 0; i < n && ntitles < MAXTITLES; i++) {
        if (!selectable (items[i]))
            continue;
        titles[ntitles] = items[i];
        tx[ntitles] = x;
        tw[ntitles] = ulen (items[i]->name) + 2;
        x += tw[ntitles];
        ntitles++;
    }
}

static int
bottom_limit (void)
{
    return prows >= 12 ? prows - 1 : prows;     /* the hint row */
}

static void
layout_level (int L)
{
    struct level *m = &lv[L];
    const menuitem *items[MAXITEMS];
    int i, w, h, x, y, maxh;
    const char *title = m->popup ? menu_fullname (m->name) : NULL;
    m->n = getitems (m->name, items);
    m->namew = m->keyw = m->hassub = m->strip = 0;
    for (i = 0; i < m->n; i++) {
        int nw;
        if (!selectable (items[i]))
            continue;
        if (palette_item (items[i]) >= 0)
            m->strip = STRIPW + 2;
        nw = ulen (items[i]->name) + (hasdialog (items[i]) ? ulen (G->ell) : 0);
        if (nw > m->namew)
            m->namew = nw;
        if (items[i]->key && ulen (items[i]->key) > m->keyw)
            m->keyw = ulen (items[i]->key);
        if (items[i]->type == MENU_SUBMENU)
            m->hassub = 1;
    }
    /* border, space, mark and space, name, keys, arrow, space, border */
    w = 1 + 1 + 2 + m->namew + m->strip + (m->keyw ? 3 + m->keyw : 0) + (m->hassub ? 2 : 0) + 2 + 1;
    if (title && ulen (title) + 6 > w)
        w = ulen (title) + 6;
    if (w > pcols)
        w = pcols;
    h = m->n + 2;
    if (L == 0) {
        if (m->popup) {
            x = m->ax;
            y = m->ay;
        } else {
            x = barsel >= 0 && barsel < ntitles ? tx[barsel] - 1 : 0;
            y = 1;
        }
    } else {
        struct level *p = &lv[L - 1];
        x = p->x + p->w - 1;
        y = p->y + (m->pitem - p->top);
        if (x + w > pcols && p->x - w + 1 >= 0)
            x = p->x - w + 1;
    }
    maxh = bottom_limit () - (m->popup || L ? 0 : 1);
    if (h > maxh)
        h = maxh;
    if (h < 3)
        h = 3;
    if (y + h > bottom_limit ())
        y = bottom_limit () - h;
    if (y < (m->popup || L ? 0 : 1))
        y = m->popup || L ? 0 : 1;
    if (x + w > pcols)
        x = pcols - w;
    if (x < 0)
        x = 0;
    m->x = x, m->y = y, m->w = w, m->h = h;
    m->vis = h - 2;
    if (m->sel >= m->n)
        m->sel = -1;
    if (m->top > m->n - m->vis)
        m->top = m->n - m->vis;
    if (m->top < 0)
        m->top = 0;
}

static void
layout_menus (void)
{
    int L;
    layout_bar ();
    for (L = 0; L < nlv; L++)
        layout_level (L);
}

static void
draw_bar (void)
{
    int i;
    fill (0, 0, 1, pcols, C_BAR);
    for (i = 0; i < ntitles; i++) {
        int mn[MAXTITLES], j;
        const char *name = titles[i]->name;
        int sel = i == barsel;
        uint32_t bg = sel ? C_SELBG : C_BAR, fg = sel ? C_SELFG : C_TEXT;
        if (tx[i] + tw[i] > pcols)
            break;
        mnemonics (titles, ntitles, mn, 0);
        fill (0, tx[i], 1, tw[i], bg);
        for (j = 0; name[j]; j = unext (name, j)) {
            char c[8];
            int k = unext (name, j) - j;
            memcpy (c, name + j, k);
            c[k] = 0;
            if (j == mn[i])
                setc (sel ? C_SELFG : C_ACCENT, bg, NCSTYLE_UNDERLINE | NCSTYLE_BOLD);
            else
                setc (fg, bg, sel ? NCSTYLE_BOLD : NCSTYLE_NONE);
            put (0, tx[i] + 1 + ucols (name, 0, j), c, 1);
        }
    }
}

static void
draw_level (int L)
{
    struct level *m = &lv[L];
    const menuitem *items[MAXITEMS];
    int mn[MAXITEMS];
    int r, n = getitems (m->name, items);
    box (m->y, m->x, m->h, m->w, m->popup && L == 0 ? menu_fullname (m->name) : NULL);
    mnemonics (items, n, mn, 1);
    for (r = 0; r < m->vis && m->top + r < n; r++) {
        int i = m->top + r, y = m->y + 1 + r, j, col;
        const menuitem *it = items[i];
        int sel = i == m->sel;
        uint32_t bg = sel ? C_SELBG : C_PANEL, fg = sel ? C_SELFG : C_TEXT;
        if (!selectable (it)) {
            setc (C_BORDER, C_PANEL, NCSTYLE_NONE);
            putg (y, m->x, G->lt);
            for (j = m->x + 1; j < m->x + m->w - 1; j++)
                putg (y, j, G->h);
            putg (y, m->x + m->w - 1, G->rt);
            continue;
        }
        fill (y, m->x + 1, 1, m->w - 2, bg);
        if ((it->flags & (MENUFLAG_RADIO | MENUFLAG_CHECKBOX)) && menu_enabled (it, uihc)) {
            setc (sel ? C_SELFG : C_ACCENT, bg, NCSTYLE_BOLD);
            putg (y, m->x + 2, it->flags & MENUFLAG_RADIO ? G->radio : G->check);
        }
        col = m->x + 4;
        for (j = 0; it->name[j]; j = unext (it->name, j)) {
            char c[8];
            int k = unext (it->name, j) - j;
            if (col >= m->x + m->w - 2)
                break;
            memcpy (c, it->name + j, k);
            c[k] = 0;
            if (j == mn[i])
                setc (sel ? C_SELFG : C_ACCENT, bg, NCSTYLE_UNDERLINE | (sel ? NCSTYLE_BOLD : 0));
            else
                setc (fg, bg, sel ? NCSTYLE_BOLD : NCSTYLE_NONE);
            col += put (y, col, c, 1);
        }
        if (hasdialog (it)) {
            setc (sel ? C_SELFG : C_DIM, bg, NCSTYLE_NONE);
            put (y, col, G->ell, m->x + m->w - 2 - col);
        }
        if (m->strip && palette_item (it) >= 0) {
            int sx = m->x + 4 + m->namew + 2, k;
            for (k = 0; k < STRIPW && sx + k < m->x + m->w - 2; k++) {
                int r, g, b;
                palettecolor (palette_item (it), (k + 0.5) / STRIPW, &r, &g, &b);
                setc (C_TEXT, ((uint32_t) r << 16) | ((uint32_t) g << 8) | (uint32_t) b, NCSTYLE_NONE);
                put (y, sx + k, " ", 1);
            }
        }
        if (it->key) {
            setc (sel ? C_SELFG : C_DIM, bg, NCSTYLE_NONE);
            put (y, m->x + m->w - 2 - (m->hassub ? 2 : 0) - ulen (it->key), it->key, m->keyw);
        }
        if (it->type == MENU_SUBMENU) {
            setc (sel ? C_SELFG : C_TEXT, bg, NCSTYLE_NONE);
            putg (y, m->x + m->w - 3, G->sub);
        }
    }
    setc (C_ACCENT, C_PANEL, NCSTYLE_NONE);
    if (m->top > 0)
        putg (m->y, m->x + m->w / 2, G->up);
    if (m->top + m->vis < n)
        putg (m->y + m->h - 1, m->x + m->w / 2, G->down);
}

static void
close_menus (void)
{
    if (nlv || barmode)
        dirty = 1;
    nlv = 0;
    barmode = BAR_HIDDEN;
    barsel = -1;
    sub_at = 0;
}

static int
first_selectable (const char *name)
{
    const menuitem *items[MAXITEMS];
    int n = getitems (name, items), i;
    for (i = 0; i < n; i++)
        if (selectable (items[i]))
            return i;
    return -1;
}

static void
open_bar_menu (int t, int bykeyboard)
{
    layout_bar ();
    if (t < 0 || t >= ntitles)
        return;
    barmode = BAR_ACTIVE;
    barsel = t;
    nlv = 1;
    memset (&lv[0], 0, sizeof (lv[0]));
    lv[0].name = titles[t]->shortname;
    lv[0].sel = bykeyboard ? first_selectable (lv[0].name) : -1;
    sub_at = 0;
    dirty = 1;
}

static void
open_popup (const char *name, int x, int y)
{
    close_menus ();
    nlv = 1;
    memset (&lv[0], 0, sizeof (lv[0]));
    lv[0].name = name;
    lv[0].popup = 1;
    lv[0].ax = x;
    lv[0].ay = y;
    lv[0].sel = first_selectable (name);
    dirty = 1;
}

static void
open_sub (int L, int i, int bykeyboard)
{
    const menuitem *items[MAXITEMS];
    int n = getitems (lv[L].name, items);
    if (i < 0 || i >= n || items[i]->type != MENU_SUBMENU || L + 1 >= MAXLEVELS)
        return;
    if (nlv > L + 1 && lv[L + 1].pitem == i && !strcmp (lv[L + 1].name, items[i]->shortname)) {
        nlv = L + 2;
        if (bykeyboard && lv[L + 1].sel < 0)
            lv[L + 1].sel = first_selectable (lv[L + 1].name);
        dirty = 1;
        return;
    }
    memset (&lv[L + 1], 0, sizeof (lv[0]));
    lv[L + 1].name = items[i]->shortname;
    lv[L + 1].pitem = i;
    lv[L + 1].sel = bykeyboard ? first_selectable (items[i]->shortname) : -1;
    nlv = L + 2;
    sub_at = 0;
    dirty = 1;
}

static void
ensure_visible (struct level *m)
{
    if (m->sel < 0)
        return;
    if (m->sel < m->top)
        m->top = m->sel;
    if (m->sel >= m->top + m->vis)
        m->top = m->sel - m->vis + 1;
}

/* XaoS takes it from here: the menus close first, as the item may open a
   dialog, help, or another menu */
static void
choose (const menuitem * it)
{
    close_menus ();
    ui_menuactivate (it, NULL);
}

static void
choose_in (int L, int i, int bykeyboard)
{
    const menuitem *items[MAXITEMS];
    int n = getitems (lv[L].name, items);
    if (i < 0 || i >= n || !selectable (items[i]))
        return;
    lv[L].sel = i;
    if (items[i]->type == MENU_SUBMENU)
        open_sub (L, i, bykeyboard);
    else
        choose (items[i]);
}

static void
help_on (const char *name)
{
    char n[256];
    snprintf (n, sizeof (n), "%s", name);
    close_menus ();
    ui_help (n);
}

static int
menu_key (uint32_t id, const ncinput * ni)
{
    struct level *m = &lv[nlv - 1];
    const menuitem *items[MAXITEMS];
    int n, i, step = 0;
    layout_menus ();
    n = getitems (m->name, items);
    dirty = 1;
    switch (id) {
        case NCKEY_UP:
            step = -1;
            break;
        case NCKEY_DOWN:
        case NCKEY_TAB:
            step = (id == NCKEY_TAB && (ni->modifiers & NCKEY_MOD_SHIFT)) ? -1 : 1;
            break;
        case NCKEY_HOME:
        case NCKEY_PGUP:
            for (i = 0; i < n && !selectable (items[i]); i++);
            if (id == NCKEY_PGUP && m->sel >= 0)
                for (i = m->sel - m->vis + 1 > 0 ? m->sel - m->vis + 1 : 0; i < n && !selectable (items[i]); i++);
            m->sel = i < n ? i : -1;
            ensure_visible (m);
            return 1;
        case NCKEY_END:
        case NCKEY_PGDOWN:
            for (i = n - 1; i >= 0 && !selectable (items[i]); i--);
            if (id == NCKEY_PGDOWN && m->sel >= 0)
                for (i = m->sel + m->vis - 1 < n - 1 ? m->sel + m->vis - 1 : n - 1; i >= 0 && !selectable (items[i]); i--);
            m->sel = i;
            ensure_visible (m);
            return 1;
        case NCKEY_RIGHT:
            if (m->sel >= 0 && items[m->sel]->type == MENU_SUBMENU)
                open_sub (nlv - 1, m->sel, 1);
            else if (!lv[0].popup && barmode == BAR_ACTIVE)
                open_bar_menu ((barsel + 1) % ntitles, 1);
            return 1;
        case NCKEY_LEFT:
            if (nlv > 1)
                nlv--;
            else if (!lv[0].popup && barmode == BAR_ACTIVE)
                open_bar_menu ((barsel + ntitles - 1) % ntitles, 1);
            return 1;
        case NCKEY_ENTER:
        case ' ':
            if (m->sel >= 0)
                choose_in (nlv - 1, m->sel, 1);
            else if (n)
                m->sel = first_selectable (m->name);
            return 1;
        case NCKEY_ESC:
            if (nlv > 1)
                nlv--;
            else
                close_menus ();
            return 1;
        case NCKEY_F10:
            close_menus ();
            return 1;
        case NCKEY_F01:
        case '?':
            help_on (m->sel >= 0 ? items[m->sel]->shortname : m->name);
            return 1;
    }
    if (step) {
        if (!n)
            return 1;
        i = m->sel;
        do {
            i += step;
            if (i < 0)
                i = n - 1;
            if (i >= n)
                i = 0;
        }
        while (!selectable (items[i]) && i != m->sel);
        m->sel = i;
        if (nlv > (int) (m - lv) + 1)
            nlv = m - lv + 1;
        ensure_visible (m);
        return 1;
    }
    if (id < 128 && isgraph (id) && !(ni->modifiers & (NCKEY_MOD_CTRL | NCKEY_MOD_ALT))) {
        int mn[MAXITEMS], ch = id;
        if (ni->eff_text[0] && ni->eff_text[0] < 128)
            ch = ni->eff_text[0];
        else if ((ni->modifiers & NCKEY_MOD_SHIFT) && id >= 'a' && id <= 'z')
            ch = id - 'a' + 'A';
        /* the shortcut shown beside an item, as typed, then any case */
        for (i = 0; i < n; i++)
            if (selectable (items[i]) && onekey (items[i]) == ch) {
                choose_in (nlv - 1, i, 1);
                return 1;
            }
        for (i = 0; i < n; i++)
            if (selectable (items[i]) && onekey (items[i]) < 128 && tolower (onekey (items[i])) == tolower (ch)) {
                choose_in (nlv - 1, i, 1);
                return 1;
            }
        mnemonics (items, n, mn, 1);
        for (i = 0; i < n; i++)
            if (mn[i] >= 0 && tolower ((unsigned char) items[i]->name[mn[i]]) == tolower (id)) {
                choose_in (nlv - 1, i, 1);
                return 1;
            }
    }
    if ((ni->modifiers & NCKEY_MOD_ALT) && id < 128 && isalnum (id) && !lv[0].popup) {
        int mn[MAXTITLES];
        mnemonics (titles, ntitles, mn, 0);
        for (i = 0; i < ntitles; i++)
            if (mn[i] >= 0 && tolower ((unsigned char) titles[i]->name[mn[i]]) == tolower (id))
                open_bar_menu (i, 1);
    }
    return 1;
}

/* the menu and item under a cell; 0 when outside every dropdown */
static int
menu_hit (int col, int row, int *L, int *item)
{
    int l;
    for (l = nlv - 1; l >= 0; l--) {
        struct level *m = &lv[l];
        if (col >= m->x && col < m->x + m->w && row >= m->y && row < m->y + m->h) {
            *L = l;
            *item = -1;
            if (row > m->y && row < m->y + m->h - 1 && col > m->x && col < m->x + m->w - 1) {
                const menuitem *items[MAXITEMS];
                int n = getitems (m->name, items), i = m->top + row - m->y - 1;
                if (i < n && selectable (items[i]))
                    *item = i;
            }
            return 1;
        }
    }
    return 0;
}

static int
title_at (int col)
{
    int i;
    for (i = 0; i < ntitles; i++)
        if (col >= tx[i] && col < tx[i] + tw[i])
            return i;
    return -1;
}

static int
menu_mouse (int kind, int col, int row)
{
    int onbar = BARSHOWN && row == 0;
    int t = onbar ? title_at (col) : -1;
    int L = -1, i = -1, in;
    const menuitem *items[MAXITEMS];
    layout_menus ();
    in = !onbar && menu_hit (col, row, &L, &i);
    switch (kind) {
        case NCG_MOVE:
        case NCG_DRAG:
            if (onbar) {
                if (!nlv)
                    return 0;   /* idle: nothing happens until a click */
                if (t >= 0 && t != barsel && !lv[0].popup)
                    open_bar_menu (t, 0);
                return 1;
            }
            if (in) {
                if (i >= 0 && lv[L].sel != i) {
                    lv[L].sel = i;
                    if (nlv > L + 1 && lv[L + 1].pitem != i)
                        nlv = L + 1;
                    getitems (lv[L].name, items);
                    if (items[i]->type == MENU_SUBMENU) {
                        if (kind == NCG_DRAG)
                            open_sub (L, i, 0);
                        else
                            sub_level = L, sub_item = i, sub_at = now_ms () + SUBMENU_MS;
                    }
                    dirty = 1;
                }
                return 1;
            }
            return nlv ? 1 : 0;
        case NCG_PRESS:
            if (onbar) {
                if (t >= 0) {
                    if (nlv && barsel == t && !lv[0].popup)
                        close_menus ();
                    else
                        open_bar_menu (t, 0), pressed_on_bar = 1;
                } else
                    close_menus ();
                return 1;
            }
            pressed_on_bar = 0;
            if (in) {
                if (i >= 0) {
                    lv[L].sel = i;
                    if (nlv > L + 1 && lv[L + 1].pitem != i)
                        nlv = L + 1;
                    getitems (lv[L].name, items);
                    if (items[i]->type == MENU_SUBMENU)
                        open_sub (L, i, 0);
                    dirty = 1;
                }
                return 1;
            }
            if (!nlv && barmode == BAR_HIDDEN)
                return 0;       /* the bar idle: a click on the picture zooms */
            close_menus ();
            return 1;
        case NCG_RELEASE:
            if (!nlv && barmode == BAR_HIDDEN)
                return onbar;
            if (in && i >= 0) {
                getitems (lv[L].name, items);
                if (items[i]->type != MENU_SUBMENU)
                    choose (items[i]);
                else
                    open_sub (L, i, 0);
            }
            return 1;
        case NCG_WHEELUP:
        case NCG_WHEELDOWN:
            if (!nlv)
                return 0;       /* the bar alone: the wheel zooms */
            if (in) {
                lv[L].top += kind == NCG_WHEELUP ? -3 : 3;
                dirty = 1;
            }
            return 1;
    }
    return 1;
}

/* ---- dialogs ----------------------------------------------------------- */

#define TXTMAX 1024
#define MAXFIELDS 16

struct entry
{
    char s[TXTMAX];
    int cur, off;               /* bytes */
};

struct field
{
    const menudialog *d;
    struct entry e[2];
    int choice, nch;
    const char *const *ch;
    int on;
    /* layout */
    int y, ex[2], ew[2], bx, bw;
};

static struct
{
    int open;
    const menuitem *item;
    const menudialog *d;
    int n;
    struct field f[MAXFIELDS];
    int focus, part;            /* a field (part 0, or 1: second entry or Browse), or n + button */
    int x, y, w, h, labelw, btny, btnx[3];
    int list, listsel, listtop, lx, ly, lw, lh;
    int confirm, confirmsel;
    dialogparam *pending;
    int pressed;                /* a button held down, or -1 */
    int direct;                 /* a single file to open: only the picker shows */
} dg;
static const char *const btnlabel[3] = { "OK", "Cancel", "Help" };

static void picker_open (int field, int direct);

static void
fmtnum (char *buf, size_t size, number_t v)
{
    int p;
    for (p = 6; p <= 21; p++) {
        snprintf (buf, size, "%.*g", p, (double) v);
        if ((number_t) strtod (buf, NULL) == v)
            return;
    }
}

static void
entry_set (struct entry *e, const char *s)
{
    snprintf (e->s, sizeof (e->s), "%s", s ? s : "");
    e->cur = strlen (e->s);
    e->off = 0;
}

static int
istext (int type)
{
    return type == DIALOG_INT || type == DIALOG_FLOAT || type == DIALOG_STRING || type == DIALOG_KEYSTRING || type == DIALOG_IFILE || type == DIALOG_OFILE;
}

static int
isfile (int type)
{
    return type == DIALOG_IFILE || type == DIALOG_OFILE;
}

static int
nparts (const struct field *f)
{
    return f->d->type == DIALOG_COORD || isfile (f->d->type) ? 2 : 1;
}

static void
dialog_layout (void)
{
    int i, fw = 0, w, h, gap, avail;
    dg.labelw = 0;
    for (i = 0; i < dg.n; i++) {
        struct field *f = &dg.f[i];
        int lw = ulen (f->d->question), ww;
        if (lw > dg.labelw)
            dg.labelw = lw;
        switch (f->d->type) {
            case DIALOG_INT:
                ww = 14;
                break;
            case DIALOG_FLOAT:
                ww = 26;
                break;
            case DIALOG_COORD:
                ww = 2 * 24 + 5;
                break;
            case DIALOG_CHOICE:
                {
                    int j;
                    ww = 0;
                    for (j = 0; j < f->nch; j++)
                        if (ulen (f->ch[j]) > ww)
                            ww = ulen (f->ch[j]);
                    ww += 4;
                }
                break;
            case DIALOG_ONOFF:
                ww = 3;
                break;
            case DIALOG_IFILE:
            case DIALOG_OFILE:
                ww = 40 + 1 + ulen (G->browse) + 2;
                break;
            default:
                ww = 40;
        }
        if (ww > fw)
            fw = ww;
    }
    w = 3 + dg.labelw + 2 + fw + 3;
    if (w < 34)
        w = 34;
    if (ulen (dg.item->name) + 8 > w)
        w = ulen (dg.item->name) + 8;
    if (w > pcols - 2)
        w = pcols - 2;
    if (w < 20)
        w = pcols;
    avail = w - 3 - dg.labelw - 2 - 3;
    if (avail < 8) {            /* a narrow terminal: labels above fields would be better, cut them */
        dg.labelw = w - 3 - 2 - 3 - 8 > 4 ? w - 3 - 2 - 3 - 8 : 4;
        avail = w - 3 - dg.labelw - 2 - 3;
    }
    gap = 1;
    h = 2 + 1 + dg.n * 2 + 1 + 1;
    if (h > prows - 1)
        gap = 0, h = 2 + 1 + dg.n + 1 + 1;
    if (h > prows)
        h = prows;
    dg.w = w, dg.h = h;
    dg.x = (pcols - w) / 2;
    dg.y = (prows - h) / 2;
    for (i = 0; i < dg.n; i++) {
        struct field *f = &dg.f[i];
        int x = dg.x + 3 + dg.labelw + 2, ww = avail;
        f->y = dg.y + 2 + i * (gap + 1);
        switch (f->d->type) {
            case DIALOG_INT:
                ww = ww < 14 ? ww : 14;
                break;
            case DIALOG_FLOAT:
                ww = ww < 26 ? ww : 26;
                break;
            case DIALOG_CHOICE:
                {
                    int j, m = 0;
                    for (j = 0; j < f->nch; j++)
                        if (ulen (f->ch[j]) > m)
                            m = ulen (f->ch[j]);
                    ww = ww < m + 4 ? ww : m + 4;
                }
                break;
            case DIALOG_ONOFF:
                ww = 3;
                break;
        }
        f->ex[0] = x;
        f->ew[0] = ww;
        f->ew[1] = 0;
        f->bw = 0;
        if (f->d->type == DIALOG_COORD) {
            f->ew[0] = (ww - 5) / 2;
            f->ex[1] = x + f->ew[0] + 3;
            f->ew[1] = f->ew[0];
        } else if (isfile (f->d->type)) {
            f->bw = ulen (G->browse) + 2;
            f->ew[0] = ww - f->bw - 1;
            f->bx = x + f->ew[0] + 1;
        }
    }
    dg.btny = dg.y + dg.h - 2;
    {
        int bw = 0, x;
        for (i = 0; i < 3; i++)
            bw += ulen (btnlabel[i]) + 2 + (i ? 2 : 0);
        x = dg.x + dg.w - 3 - bw;
        if (x < dg.x + 1)
            x = dg.x + 1;
        for (i = 0; i < 3; i++) {
            dg.btnx[i] = x;
            x += ulen (btnlabel[i]) + 2 + 2;
        }
    }
}

static void
draw_entry (int y, int x, int w, struct entry *e, int focused)
{
    int c, vis, b, cb;
    char cell[8];
    if (w <= 0)
        return;
    /* keep the cursor in view */
    if (e->cur < e->off)
        e->off = e->cur;
    while (ucols (e->s, e->off, e->cur) > w - 1)
        e->off = unext (e->s, e->off);
    fill (y, x, 1, w, focused ? C_FIELDF : C_FIELD);
    setc (focused ? 0xffffff : C_TEXT, focused ? C_FIELDF : C_FIELD, NCSTYLE_NONE);
    vis = put (y, x, e->s + e->off, w);
    (void) vis;
    if (focused) {
        c = ucols (e->s, e->off, e->cur);
        cb = e->cur;
        b = unext (e->s, cb) - cb;
        if (b) {
            memcpy (cell, e->s + cb, b);
            cell[b] = 0;
        } else
            strcpy (cell, " ");
        setc (C_FIELD, C_ACCENT, NCSTYLE_NONE);
        put (y, x + c, cell, 1);
    }
}

static void
draw_dialog (void)
{
    int i;
    if (dg.direct)
        return;
    box (dg.y, dg.x, dg.h, dg.w, dg.item->name);
    for (i = 0; i < dg.n; i++) {
        struct field *f = &dg.f[i];
        int foc = dg.focus == i;
        if (f->y >= dg.btny)
            break;
        setc (foc ? C_ACCENT : C_TEXT, C_PANEL, foc ? NCSTYLE_BOLD : NCSTYLE_NONE);
        put (f->y, dg.x + 3, f->d->question, dg.labelw);
        switch (f->d->type) {
            case DIALOG_COORD:
                draw_entry (f->y, f->ex[0], f->ew[0], &f->e[0], foc && dg.part == 0);
                setc (C_DIM, C_PANEL, NCSTYLE_NONE);
                put (f->y, f->ex[0] + f->ew[0], " + ", 3);
                draw_entry (f->y, f->ex[1], f->ew[1], &f->e[1], foc && dg.part == 1);
                setc (C_DIM, C_PANEL, NCSTYLE_NONE);
                put (f->y, f->ex[1] + f->ew[1], " i", 2);
                break;
            case DIALOG_CHOICE:
                {
                    uint32_t bg = foc ? C_FIELDF : C_FIELD;
                    fill (f->y, f->ex[0], 1, f->ew[0], bg);
                    setc (foc ? 0xffffff : C_TEXT, bg, NCSTYLE_NONE);
                    put (f->y, f->ex[0] + 1, f->choice >= 0 && f->choice < f->nch ? f->ch[f->choice] : "", f->ew[0] - 3);
                    setc (foc ? C_ACCENT : C_DIM, bg, NCSTYLE_NONE);
                    putg (f->y, f->ex[0] + f->ew[0] - 2, G->drop);
                }
                break;
            case DIALOG_ONOFF:
                setc (foc ? C_SELFG : C_TEXT, foc ? C_SELBG : C_FIELD, NCSTYLE_BOLD);
                put (f->y, f->ex[0], f->on ? "[x]" : "[ ]", 3);
                break;
            default:
                draw_entry (f->y, f->ex[0], f->ew[0], &f->e[0], foc && dg.part == 0);
                if (isfile (f->d->type)) {
                    char b[32];
                    snprintf (b, sizeof (b), " %s ", G->browse);
                    if (foc && dg.part == 1)
                        setc (C_SELFG, C_SELBG, NCSTYLE_BOLD);
                    else
                        setc (C_TEXT, C_BUTTON, NCSTYLE_NONE);
                    put (f->y, f->bx, b, f->bw);
                }
        }
    }
    for (i = 0; i < 3; i++)
        button (dg.btny, dg.btnx[i], btnlabel[i], dg.focus == dg.n + i || dg.pressed == i, i == 0);
    if (dg.list) {
        struct field *f = &dg.f[dg.focus];
        int r;
        dg.lw = f->ew[0];
        dg.lh = f->nch + 2;
        if (dg.lh > prows - 2)
            dg.lh = prows - 2;
        dg.lx = f->ex[0] - 1;
        dg.ly = f->y + 1;
        if (dg.ly + dg.lh > prows)
            dg.ly = prows - dg.lh;
        if (dg.ly < 0)
            dg.ly = 0;
        dg.lw += 2;
        if (dg.listsel < dg.listtop)
            dg.listtop = dg.listsel;
        if (dg.listsel >= dg.listtop + dg.lh - 2)
            dg.listtop = dg.listsel - (dg.lh - 3);
        box (dg.ly, dg.lx, dg.lh, dg.lw, NULL);
        for (r = 0; r < dg.lh - 2 && dg.listtop + r < f->nch; r++) {
            int k = dg.listtop + r, s = k == dg.listsel;
            fill (dg.ly + 1 + r, dg.lx + 1, 1, dg.lw - 2, s ? C_SELBG : C_PANEL);
            setc (s ? C_SELFG : C_TEXT, s ? C_SELBG : C_PANEL, k == f->choice ? NCSTYLE_BOLD : NCSTYLE_NONE);
            put (dg.ly + 1 + r, dg.lx + 2, f->ch[k], dg.lw - 4);
        }
    }
    if (dg.confirm) {
        const char *q = "The file exists. Replace it?";
        int w = ulen (q) + 8, h = 6, x = (pcols - w) / 2, y = (prows - h) / 2;
        box (y, x, h, w, "Save");
        setc (C_TEXT, C_PANEL, NCSTYLE_NONE);
        put (y + 2, x + 4, q, w - 8);
        button (y + 4, x + w - 21, "Replace", dg.confirmsel == 0, 0);
        button (y + 4, x + w - 10, "Cancel", dg.confirmsel == 1, 0);
    }
}

static void
dialog_close (void)
{
    dg.open = 0;
    dg.list = 0;
    dg.confirm = 0;
    dirty = 1;
}

static void
dialog_cancel (void)
{
    if (dg.pending)
        menu_destroydialog (dg.item, dg.pending, uihc);
    dg.pending = NULL;
    dialog_close ();
}

static void
dialog_finish (dialogparam * p)
{
    const menuitem *it = dg.item;
    dg.pending = NULL;
    dialog_close ();
    ui_menuactivate (it, p);
}

static void
dialog_ok (void)
{
    dialogparam *p = (dialogparam *) calloc (dg.n ? dg.n : 1, sizeof (dialogparam));
    int i, exists = 0;
    for (i = 0; i < dg.n; i++) {
        struct field *f = &dg.f[i];
        switch (f->d->type) {
            case DIALOG_INT:
                p[i].dint = (int) strtol (f->e[0].s, NULL, 10);
                break;
            case DIALOG_FLOAT:
                p[i].number = ui_getfloat (f->e[0].s);
                break;
            case DIALOG_COORD:
                p[i].dcoord[0] = ui_getfloat (f->e[0].s);
                p[i].dcoord[1] = ui_getfloat (f->e[1].s);
                break;
            case DIALOG_STRING:
            case DIALOG_KEYSTRING:
                p[i].dstring = mystrdup (f->e[0].s);
                break;
            case DIALOG_IFILE:
            case DIALOG_OFILE:
                {
                    struct stat st;
                    p[i].dpath = mystrdup (f->e[0].s);
                    if (f->d->type == DIALOG_OFILE && !stat (f->e[0].s, &st) && S_ISREG (st.st_mode))
                        exists = 1;
                }
                break;
            case DIALOG_CHOICE:
                p[i].dint = f->choice;
                break;
            case DIALOG_ONOFF:
                p[i].dint = f->on;
                break;
        }
    }
    if (exists) {
        dg.pending = p;
        dg.confirm = 1;
        dg.confirmsel = 0;
        dirty = 1;
        return;
    }
    dialog_finish (p);
}

void
ncgui_dialog (const char *name)
{
    const menuitem *item = menu_findcommand (name);
    const menudialog *d;
    int i;
    if (!item || !(d = menu_getdialog (NULL, item)))
        return;
    close_menus ();
    memset (&dg, 0, sizeof (dg));
    dg.item = item;
    dg.d = d;
    dg.pressed = -1;
    for (i = 0; d[i].question && i < MAXFIELDS; i++) {
        struct field *f = &dg.f[i];
        char s[TXTMAX];
        f->d = d + i;
        switch (d[i].type) {
            case DIALOG_INT:
                snprintf (s, sizeof (s), "%i", d[i].defint);
                entry_set (&f->e[0], s);
                break;
            case DIALOG_FLOAT:
                fmtnum (s, sizeof (s), d[i].deffloat);
                entry_set (&f->e[0], s);
                break;
            case DIALOG_COORD:
                fmtnum (s, sizeof (s), d[i].deffloat);
                entry_set (&f->e[0], s);
                fmtnum (s, sizeof (s), d[i].deffloat2);
                entry_set (&f->e[1], s);
                break;
            case DIALOG_STRING:
            case DIALOG_KEYSTRING:
                entry_set (&f->e[0], d[i].defstr);
                break;
            case DIALOG_IFILE:
                {
                    /* "fract*.xpf": the pattern is for the picker, the field
                       starts empty, or with the folder the pattern names */
                    const char *ds = d[i].defstr, *star = ds ? strchr (ds, '*') : NULL;
                    if (star && lastsep (ds) && lastsep (ds) < star) {
                        snprintf (s, sizeof (s), "%.*s", (int) (lastsep (ds) - ds + 1), ds);
                        entry_set (&f->e[0], s);
                    } else
                        entry_set (&f->e[0], ds && !star ? ds : "");
                }
                break;
            case DIALOG_OFILE:
                {
                    char base[256];
                    int k = 0;
                    const char *ext = strchr (d[i].defstr, '*');
                    while (d[i].defstr[k] && d[i].defstr[k] != '*' && k < 255)
                        base[k] = d[i].defstr[k], k++;
                    base[k] = 0;
                    entry_set (&f->e[0], ui_getfile (base, ext ? ext + 1 : ""));
                }
                break;
            case DIALOG_CHOICE:
                f->ch = (const char *const *) d[i].defstr;
                for (f->nch = 0; f->ch[f->nch]; f->nch++);
                f->choice = d[i].defint;
                break;
            case DIALOG_ONOFF:
                f->on = d[i].defint;
                break;
        }
    }
    dg.n = i;
    dg.open = 1;
    dirty = 1;
    if (dg.n == 1 && d[0].type == DIALOG_IFILE)
        picker_open (0, 1);
}

static void
focus_move (int dir)
{
    int stops = dg.n + 3;
    dg.list = 0;
    if (dir > 0) {
        if (dg.focus < dg.n && dg.part == 0 && nparts (&dg.f[dg.focus]) == 2)
            dg.part = 1;
        else
            dg.focus = (dg.focus + 1) % stops, dg.part = 0;
    } else {
        if (dg.focus < dg.n && dg.part == 1)
            dg.part = 0;
        else {
            dg.focus = (dg.focus + stops - 1) % stops;
            dg.part = dg.focus < dg.n && nparts (&dg.f[dg.focus]) == 2 ? 1 : 0;
        }
    }
    dirty = 1;
}

/* editing keys for a text entry; 1 when taken */
static int
entry_key (struct entry *e, uint32_t id, const ncinput * ni)
{
    int ctrl = ni->modifiers & NCKEY_MOD_CTRL;
    uint32_t k = id < 128 ? tolower (id) : id;
    if (ctrl) {
        switch (k) {
            case 'a':
                e->cur = 0;
                return 1;
            case 'e':
                e->cur = strlen (e->s);
                return 1;
            case 'u':
                memmove (e->s, e->s + e->cur, strlen (e->s + e->cur) + 1);
                e->cur = 0;
                return 1;
            case 'k':
                e->s[e->cur] = 0;
                return 1;
            case 'w':
                {
                    int i = e->cur;
                    while (i > 0 && e->s[i - 1] == ' ')
                        i--;
                    while (i > 0 && e->s[i - 1] != ' ' && e->s[i - 1] != '/')
                        i--;
                    memmove (e->s + i, e->s + e->cur, strlen (e->s + e->cur) + 1);
                    e->cur = i;
                }
                return 1;
        }
        return 0;
    }
    switch (id) {
        case NCKEY_LEFT:
            e->cur = uprev (e->s, e->cur);
            return 1;
        case NCKEY_RIGHT:
            e->cur = unext (e->s, e->cur);
            return 1;
        case NCKEY_HOME:
            e->cur = 0;
            return 1;
        case NCKEY_END:
            e->cur = strlen (e->s);
            return 1;
        case NCKEY_BACKSPACE:
            if (e->cur > 0) {
                int p = uprev (e->s, e->cur);
                memmove (e->s + p, e->s + e->cur, strlen (e->s + e->cur) + 1);
                e->cur = p;
            }
            return 1;
        case NCKEY_DEL:
            if (e->s[e->cur]) {
                int nx = unext (e->s, e->cur);
                memmove (e->s + e->cur, e->s + nx, strlen (e->s + nx) + 1);
            }
            return 1;
    }
    if (id >= 32 && id < 0x110000 && id != 127 && !(id >= NCKEY_INVALID && id <= NCKEY_EOF) && !(ni->modifiers & NCKEY_MOD_ALT)) {
        char u[8];
        uint32_t c = ni->eff_text[0] ? ni->eff_text[0] : id;
        int n, len = strlen (e->s);
        if (c == id && (ni->modifiers & NCKEY_MOD_SHIFT) && id >= 'a' && id <= 'z')
            c -= 'a' - 'A';
        n = utf8_encode (c, u);
        if (len + n < TXTMAX - 1) {
            memmove (e->s + e->cur + n, e->s + e->cur, len - e->cur + 1);
            memcpy (e->s + e->cur, u, n);
            e->cur += n;
        }
        return 1;
    }
    return 0;
}

static void
dialog_button (int b)
{
    switch (b) {
        case 0:
            dialog_ok ();
            break;
        case 1:
            dialog_cancel ();
            break;
        case 2:
            ui_help (dg.item->shortname);
            break;
    }
}

static int
dialog_key (uint32_t id, const ncinput * ni)
{
    struct field *f = dg.focus < dg.n ? &dg.f[dg.focus] : NULL;
    dirty = 1;
    if (dg.confirm) {
        switch (id) {
            case NCKEY_LEFT:
            case NCKEY_RIGHT:
            case NCKEY_TAB:
                dg.confirmsel ^= 1;
                break;
            case 'y':
            case 'r':
                dg.confirmsel = 0;
                /* fall through */
            case NCKEY_ENTER:
            case ' ':
                dg.confirm = 0;
                if (dg.confirmsel == 0)
                    dialog_finish (dg.pending);
                else
                    menu_destroydialog (dg.item, dg.pending, uihc), dg.pending = NULL;
                break;
            case 'n':
            case NCKEY_ESC:
                dg.confirm = 0;
                menu_destroydialog (dg.item, dg.pending, uihc);
                dg.pending = NULL;
                break;
        }
        return 1;
    }
    if (dg.list && f) {
        switch (id) {
            case NCKEY_UP:
                if (dg.listsel > 0)
                    dg.listsel--;
                break;
            case NCKEY_DOWN:
                if (dg.listsel < f->nch - 1)
                    dg.listsel++;
                break;
            case NCKEY_HOME:
            case NCKEY_PGUP:
                dg.listsel = 0;
                break;
            case NCKEY_END:
            case NCKEY_PGDOWN:
                dg.listsel = f->nch - 1;
                break;
            case NCKEY_ENTER:
            case ' ':
                f->choice = dg.listsel;
                dg.list = 0;
                break;
            case NCKEY_ESC:
                dg.list = 0;
                break;
        }
        return 1;
    }
    switch (id) {
        case NCKEY_ESC:
            dialog_cancel ();
            return 1;
        case NCKEY_F01:
            ui_help (dg.item->shortname);
            return 1;
        case NCKEY_TAB:
            focus_move (ni->modifiers & NCKEY_MOD_SHIFT ? -1 : 1);
            return 1;
        case NCKEY_DOWN:
            if (f && f->d->type == DIALOG_CHOICE && (ni->modifiers & NCKEY_MOD_ALT)) {
                dg.list = 1, dg.listsel = f->choice, dg.listtop = 0;
                return 1;
            }
            focus_move (1);
            return 1;
        case NCKEY_UP:
            focus_move (-1);
            return 1;
        case NCKEY_ENTER:
            if (dg.focus >= dg.n)
                dialog_button (dg.focus - dg.n);
            else if (f && isfile (f->d->type) && dg.part == 1)
                picker_open (dg.focus, 0);
            else
                dialog_ok ();
            return 1;
    }
    if (dg.focus >= dg.n) {
        if (id == NCKEY_LEFT)
            focus_move (-1);
        else if (id == NCKEY_RIGHT)
            focus_move (1);
        else if (id == ' ')
            dialog_button (dg.focus - dg.n);
        return 1;
    }
    switch (f->d->type) {
        case DIALOG_CHOICE:
            if (id == NCKEY_LEFT || id == NCKEY_RIGHT) {
                f->choice = (f->choice + (id == NCKEY_LEFT ? f->nch - 1 : 1)) % f->nch;
            } else if (id == ' ' || id == NCKEY_F04) {
                dg.list = 1, dg.listsel = f->choice, dg.listtop = 0;
            } else if (id < 128 && isalnum (id)) {
                int k, j;
                for (k = 1; k <= f->nch; k++) {
                    j = (f->choice + k) % f->nch;
                    if (tolower ((unsigned char) f->ch[j][0]) == tolower (id)) {
                        f->choice = j;
                        break;
                    }
                }
            }
            return 1;
        case DIALOG_ONOFF:
            if (id == ' ')
                f->on ^= 1;
            return 1;
        default:
            if (isfile (f->d->type) && dg.part == 1) {
                if (id == ' ')
                    picker_open (dg.focus, 0);
                else if (id == NCKEY_LEFT)
                    dg.part = 0;
                return 1;
            }
            if (f->d->type == DIALOG_COORD && dg.part == 0 && id == NCKEY_RIGHT && !f->e[0].s[f->e[0].cur]) {
                dg.part = 1;
                return 1;
            }
            if (f->d->type == DIALOG_COORD && dg.part == 1 && id == NCKEY_LEFT && f->e[1].cur == 0) {
                dg.part = 0;
                return 1;
            }
            entry_key (&f->e[dg.part], id, ni);
            return 1;
    }
}

static void
entry_click (struct entry *e, int col, int x)
{
    int c = col - x, i = e->off;
    while (c > 0 && e->s[i])
        i = unext (e->s, i), c--;
    e->cur = i;
}

static int
dialog_mouse (int kind, int col, int row)
{
    int i;
    if (kind == NCG_MOVE)
        return 1;
    if (dg.confirm) {
        int w = ulen ("The file exists. Replace it?") + 8, h = 6, x = (pcols - w) / 2, y = (prows - h) / 2;
        if (kind == NCG_RELEASE && row == y + 4) {
            if (col >= x + w - 21 && col < x + w - 21 + 9)
                dg.confirm = 0, dialog_finish (dg.pending);
            else if (col >= x + w - 10 && col < x + w - 10 + 8)
                dg.confirm = 0, menu_destroydialog (dg.item, dg.pending, uihc), dg.pending = NULL;
            dirty = 1;
        }
        return 1;
    }
    if (dg.list) {
        struct field *f = &dg.f[dg.focus];
        if (kind == NCG_WHEELUP || kind == NCG_WHEELDOWN) {
            dg.listsel += kind == NCG_WHEELUP ? -1 : 1;
            if (dg.listsel < 0)
                dg.listsel = 0;
            if (dg.listsel >= f->nch)
                dg.listsel = f->nch - 1;
            dirty = 1;
            return 1;
        }
        if (col > dg.lx && col < dg.lx + dg.lw - 1 && row > dg.ly && row < dg.ly + dg.lh - 1) {
            int k = dg.listtop + row - dg.ly - 1;
            if (k < f->nch) {
                dg.listsel = k;
                if (kind == NCG_RELEASE)
                    f->choice = k, dg.list = 0;
            }
        } else if (kind == NCG_PRESS)
            dg.list = 0;
        dirty = 1;
        return 1;
    }
    if (kind == NCG_PRESS)
        dg.pressed = -1;
    if (row == dg.btny) {
        for (i = 0; i < 3; i++)
            if (col >= dg.btnx[i] && col < dg.btnx[i] + ulen (btnlabel[i]) + 2) {
                if (kind == NCG_PRESS)
                    dg.pressed = i;
                else if (kind == NCG_RELEASE && dg.pressed == i) {
                    dg.pressed = -1;
                    dialog_button (i);
                }
                dirty = 1;
                return 1;
            }
    }
    if (kind == NCG_RELEASE && dg.pressed >= 0)
        dg.pressed = -1, dirty = 1;
    for (i = 0; i < dg.n; i++) {
        struct field *f = &dg.f[i];
        if (row != f->y)
            continue;
        if (kind == NCG_WHEELUP || kind == NCG_WHEELDOWN) {
            if (f->d->type == DIALOG_CHOICE) {
                f->choice = (f->choice + (kind == NCG_WHEELUP ? f->nch - 1 : 1)) % f->nch;
                dirty = 1;
            }
            return 1;
        }
        if (kind != NCG_PRESS && kind != NCG_DRAG)
            return 1;
        if (col >= f->ex[0] && col < f->ex[0] + f->ew[0]) {
            dg.focus = i, dg.part = 0;
            if (f->d->type == DIALOG_CHOICE && kind == NCG_PRESS)
                dg.list = 1, dg.listsel = f->choice, dg.listtop = 0;
            else if (f->d->type == DIALOG_ONOFF && kind == NCG_PRESS)
                f->on ^= 1;
            else if (istext (f->d->type) || f->d->type == DIALOG_COORD)
                entry_click (&f->e[0], col, f->ex[0]);
        } else if (f->ew[1] && col >= f->ex[1] && col < f->ex[1] + f->ew[1]) {
            dg.focus = i, dg.part = 1;
            entry_click (&f->e[1], col, f->ex[1]);
        } else if (f->bw && col >= f->bx && col < f->bx + f->bw && kind == NCG_PRESS) {
            dg.focus = i, dg.part = 1;
            picker_open (i, 0);
        } else if (col < f->ex[0] && col >= dg.x) {
            dg.focus = i, dg.part = 0;
        }
        dirty = 1;
        return 1;
    }
    return 1;
}

/* ---- file picker ------------------------------------------------------- */

struct pentry
{
    char *name;
    int dir;
};

static struct
{
    int open;
    int field;                  /* the dialog field it fills */
    int direct;                 /* choosing submits the dialog */
    int save;
    char dir[PATH_MAX];
    char ext[32];
    struct pentry *e;
    int n, sel, top;
    struct entry name;
    int focus;                  /* 0 list, 1 name, 2 OK, 3 Cancel */
    int x, y, w, h, lh, btnx[2], btny;
    long lastclick;
    int lastsel;
    char err[128];
} pk;

static int
pcmp (const void *a, const void *b)
{
    const struct pentry *x = (const struct pentry *) a, *y = (const struct pentry *) b;
    if (!strcmp (x->name, ".."))
        return -1;
    if (!strcmp (y->name, ".."))
        return 1;
    if (x->dir != y->dir)
        return y->dir - x->dir;
    return strcasecmp (x->name, y->name);
}

static void
picker_free (void)
{
    int i;
    for (i = 0; i < pk.n; i++)
        free (pk.e[i].name);
    free (pk.e);
    pk.e = NULL;
    pk.n = 0;
}

static void
picker_load (void)
{
    DIR *d;
    struct dirent *de;
    int cap = 64;
    picker_free ();
    pk.e = (struct pentry *) malloc (cap * sizeof (*pk.e));
    pk.sel = pk.top = 0;
    pk.err[0] = 0;
    d = opendir (pk.dir);
    if (!d) {
        snprintf (pk.err, sizeof (pk.err), "Can not open this folder");
        return;
    }
    while ((de = readdir (d)) != NULL) {
        char path[PATH_MAX + 256];
        struct stat st;
        int isdir, l = strlen (de->d_name), el = strlen (pk.ext);
        if (!strcmp (de->d_name, "."))
            continue;
        if (de->d_name[0] == '.' && strcmp (de->d_name, ".."))
            continue;
        if (!strcmp (de->d_name, "..") && !strcmp (pk.dir, "/"))
            continue;
        snprintf (path, sizeof (path), "%s/%s", pk.dir, de->d_name);
        if (stat (path, &st))
            continue;
        isdir = S_ISDIR (st.st_mode);
        if (!isdir && el && (l <= el || strcasecmp (de->d_name + l - el, pk.ext)))
            continue;
        if (pk.n == cap)
            cap *= 2, pk.e = (struct pentry *) realloc (pk.e, cap * sizeof (*pk.e));
        pk.e[pk.n].name = strdup (de->d_name);
        pk.e[pk.n].dir = isdir;
        pk.n++;
    }
    closedir (d);
    qsort (pk.e, pk.n, sizeof (*pk.e), pcmp);
}

static void
picker_open (int field, int direct)
{
    struct field *f = &dg.f[field];
    const char *star = f->d->defstr ? strchr (f->d->defstr, '*') : NULL;
    const char *cur = f->e[0].s;
    const char *slash = lastsep (cur);
    char cwd[PATH_MAX];
    memset (&pk.name, 0, sizeof (pk.name));
    pk.field = field;
    pk.direct = direct;
    pk.save = f->d->type == DIALOG_OFILE;
    snprintf (pk.ext, sizeof (pk.ext), "%s", star ? star + 1 : "");
    if (!getcwd (cwd, sizeof (cwd)))
        strcpy (cwd, ".");
    if (slash) {
        char d[PATH_MAX];
        snprintf (d, sizeof (d), "%.*s", (int) (slash - cur), cur);
        if (!d[0])
            strcpy (d, "/");
        if (!ISABS (d)) {
            char t[PATH_MAX * 2];
            snprintf (t, sizeof (t), "%s/%s", cwd, d);
            snprintf (d, sizeof (d), "%s", t);
        }
        if (!realpath (d, pk.dir))
            snprintf (pk.dir, sizeof (pk.dir), "%s", cwd);
        entry_set (&pk.name, strchr (slash + 1, '*') ? "" : slash + 1);
    } else {
        snprintf (pk.dir, sizeof (pk.dir), "%s", cwd);
        entry_set (&pk.name, strchr (cur, '*') ? "" : cur);
    }
    pk.focus = pk.save ? 1 : 0;
    pk.lastclick = 0;
    picker_load ();
    if (!pk.save) {             /* start on the named file, if it is there */
        int i;
        for (i = 0; i < pk.n; i++)
            if (!pk.e[i].dir && !strcmp (pk.e[i].name, pk.name.s))
                pk.sel = i;
        if (!pk.sel)            /* or on the first file */
            for (i = 0; i < pk.n; i++)
                if (!pk.e[i].dir) {
                    pk.sel = i;
                    break;
                }
    }
    pk.open = 1;
    dirty = 1;
}

static void
picker_close (int chosen)
{
    pk.open = 0;
    picker_free ();
    dirty = 1;
    if (!chosen && pk.direct)
        dialog_cancel ();
}

static void
picker_cd (const char *sub)
{
    char p[PATH_MAX * 2], r[PATH_MAX], from[256] = "";
    snprintf (p, sizeof (p), "%s/%s", pk.dir, sub);
    if (!strcmp (sub, "..")) {
        const char *s = lastsep (pk.dir);
        snprintf (from, sizeof (from), "%s", s ? s + 1 : "");
    }
    if (realpath (p, r)) {
        snprintf (pk.dir, sizeof (pk.dir), "%s", r);
        picker_load ();
        if (from[0]) {
            int i;
            for (i = 0; i < pk.n; i++)
                if (!strcmp (pk.e[i].name, from))
                    pk.sel = i;
        }
    }
    dirty = 1;
}

/* the chosen path: relative to the working folder when it is inside it */
static void
picker_choose (const char *name)
{
    char path[PATH_MAX * 2], cwd[PATH_MAX];
    struct stat st;
    size_t l;
    if (!name[0])
        return;
    if (ISABS (name))
        snprintf (path, sizeof (path), "%s", name);
    else
        snprintf (path, sizeof (path), "%s/%s", strcmp (pk.dir, "/") ? pk.dir : "", name);
    if (!stat (path, &st) && S_ISDIR (st.st_mode)) {
        char r[PATH_MAX];
        if (realpath (path, r)) {
            snprintf (pk.dir, sizeof (pk.dir), "%s", r);
            picker_load ();
            entry_set (&pk.name, "");
        }
        return;
    }
    if (!pk.save && stat (path, &st)) {
        snprintf (pk.err, sizeof (pk.err), "No such file");
        dirty = 1;
        return;
    }
    if (pk.save && pk.ext[0] && !strchr (name, '.')) {
        size_t pl = strlen (path);
        snprintf (path + pl, sizeof (path) - pl, "%s", pk.ext);
    }
    if (getcwd (cwd, sizeof (cwd)) && (l = strlen (cwd)) && !strncmp (path, cwd, l) && ISSEP (path[l]))
        memmove (path, path + l + 1, strlen (path + l + 1) + 1);
    entry_set (&dg.f[pk.field].e[0], path);
    picker_close (1);
    if (pk.direct)
        dialog_ok ();
}

static void
picker_layout (void)
{
    pk.w = pcols - 4 < 72 ? pcols - 4 : 72;
    if (pk.w < 24)
        pk.w = pcols;
    pk.h = prows - 2 < 26 ? prows - 2 : 26;
    if (pk.h < 9)
        pk.h = prows;
    pk.x = (pcols - pk.w) / 2;
    pk.y = (prows - pk.h) / 2;
    pk.lh = pk.h - 7;
    if (pk.lh < 1)
        pk.lh = 1;
    pk.btny = pk.y + pk.h - 2;
    pk.btnx[1] = pk.x + pk.w - 3 - 8;
    pk.btnx[0] = pk.btnx[1] - 2 - 6;
    if (pk.sel >= pk.n)
        pk.sel = pk.n - 1;
    if (pk.sel < 0)
        pk.sel = 0;
    if (pk.sel < pk.top)
        pk.top = pk.sel;
    if (pk.sel >= pk.top + pk.lh)
        pk.top = pk.sel - pk.lh + 1;
    if (pk.top > pk.n - pk.lh)
        pk.top = pk.n - pk.lh;
    if (pk.top < 0)
        pk.top = 0;
}

static void
draw_picker (void)
{
    int r, lx, lw, ny;
    char t[96];
    const char *home = getenv (HOMEVAR);
    char shown[PATH_MAX + 2];
    picker_layout ();
    lx = pk.x + 2;
    lw = pk.w - 4;
    snprintf (t, sizeof (t), "%s", pk.save ? "Save as" : "Open");
    box (pk.y, pk.x, pk.h, pk.w, t);
    if (home && *home && !strncmp (pk.dir, home, strlen (home)) && (ISSEP (pk.dir[strlen (home)]) || !pk.dir[strlen (home)]))
        snprintf (shown, sizeof (shown), "~%s", pk.dir + strlen (home));
    else
        snprintf (shown, sizeof (shown), "%s", pk.dir);
    setc (C_DIM, C_PANEL, NCSTYLE_NONE);
    if (ulen (shown) > lw) {
        put (pk.y + 1, lx, G->ell, lw);
        put (pk.y + 1, lx + ulen (G->ell), shown + ubytes (shown, ulen (shown) - lw + ulen (G->ell)), lw);
    } else
        put (pk.y + 1, lx, shown, lw);
    fill (pk.y + 2, lx, pk.lh, lw, C_FIELD);
    if (pk.err[0] || !pk.n) {
        setc (C_DIM, C_FIELD, NCSTYLE_ITALIC);
        put (pk.y + 2, lx + 1, pk.err[0] ? pk.err : "(no files here)", lw - 2);
    }
    for (r = 0; r < pk.lh && pk.top + r < pk.n; r++) {
        int i = pk.top + r, s = i == pk.sel;
        uint32_t bg = s ? (pk.focus == 0 ? C_SELBG : C_FIELDF) : C_FIELD;
        fill (pk.y + 2 + r, lx, 1, lw, bg);
        setc (s && pk.focus == 0 ? C_SELFG : pk.e[i].dir ? C_LINK : C_TEXT, bg, pk.e[i].dir ? NCSTYLE_BOLD : NCSTYLE_NONE);
        {
            int n = put (pk.y + 2 + r, lx + 1, pk.e[i].name, lw - 3);
            if (pk.e[i].dir)
                put (pk.y + 2 + r, lx + 1 + n, "/", 1);
        }
    }
    if (pk.n > pk.lh) {         /* a scroll bar */
        int th = pk.lh * pk.lh / pk.n, ty;
        if (th < 1)
            th = 1;
        ty = (pk.lh - th) * pk.top / (pk.n - pk.lh);
        for (r = 0; r < pk.lh; r++) {
            setc (r >= ty && r < ty + th ? C_BORDER : 0x30364a, C_FIELD, NCSTYLE_NONE);
            putg (pk.y + 2 + r, lx + lw - 1, r >= ty && r < ty + th ? G->thumb : G->track);
        }
    }
    ny = pk.y + 2 + pk.lh + 1;
    setc (pk.focus == 1 ? C_ACCENT : C_TEXT, C_PANEL, pk.focus == 1 ? NCSTYLE_BOLD : NCSTYLE_NONE);
    put (ny, lx, "Name:", 5);
    draw_entry (ny, lx + 6, lw - 6, &pk.name, pk.focus == 1);
    button (pk.btny, pk.btnx[0], pk.save ? "Save" : "Open", pk.focus == 2, 1);
    button (pk.btny, pk.btnx[1], "Cancel", pk.focus == 3, 0);
}

static void
picker_enter_sel (void)
{
    if (pk.sel < 0 || pk.sel >= pk.n)
        return;
    if (pk.e[pk.sel].dir)
        picker_cd (pk.e[pk.sel].name);
    else
        picker_choose (pk.e[pk.sel].name);
}

static int
picker_key (uint32_t id, const ncinput * ni)
{
    picker_layout ();
    dirty = 1;
    pk.err[0] = 0;
    switch (id) {
        case NCKEY_ESC:
            picker_close (0);
            return 1;
        case NCKEY_TAB:
            pk.focus = (pk.focus + (ni->modifiers & NCKEY_MOD_SHIFT ? 3 : 1)) % 4;
            return 1;
        case NCKEY_ENTER:
            if (pk.focus == 3)
                picker_close (0);
            else if (pk.focus == 0)
                picker_enter_sel ();
            else
                picker_choose (pk.name.s);
            return 1;
    }
    if (pk.focus == 0) {
        switch (id) {
            case NCKEY_UP:
                pk.sel--;
                break;
            case NCKEY_DOWN:
                pk.sel++;
                break;
            case NCKEY_PGUP:
                pk.sel -= pk.lh - 1;
                break;
            case NCKEY_PGDOWN:
                pk.sel += pk.lh - 1;
                break;
            case NCKEY_HOME:
                pk.sel = 0;
                break;
            case NCKEY_END:
                pk.sel = pk.n - 1;
                break;
            case NCKEY_LEFT:
            case NCKEY_BACKSPACE:
                picker_cd ("..");
                return 1;
            case NCKEY_RIGHT:
                if (pk.sel >= 0 && pk.sel < pk.n && pk.e[pk.sel].dir)
                    picker_cd (pk.e[pk.sel].name);
                return 1;
            default:
                if (id >= 32 && id < 0x110000 && !(id >= NCKEY_INVALID && id <= NCKEY_EOF)
                    && !(ni->modifiers & (NCKEY_MOD_CTRL | NCKEY_MOD_ALT))) {
                    /* typing goes to the name */
                    pk.focus = 1;
                    entry_set (&pk.name, "");
                    entry_key (&pk.name, id, ni);
                }
                return 1;
        }
        picker_layout ();
        if (pk.sel >= 0 && pk.sel < pk.n && !pk.e[pk.sel].dir)
            entry_set (&pk.name, pk.e[pk.sel].name);
        return 1;
    }
    if (pk.focus == 1) {
        if (id == NCKEY_UP || id == NCKEY_DOWN) {
            pk.focus = 0;
            return 1;
        }
        entry_key (&pk.name, id, ni);
        return 1;
    }
    if (id == NCKEY_LEFT || id == NCKEY_RIGHT)
        pk.focus = pk.focus == 2 ? 3 : 2;
    else if (id == ' ')
        pk.focus == 2 ? picker_choose (pk.name.s) : picker_close (0);
    return 1;
}

static int
picker_mouse (int kind, int col, int row)
{
    int lx, lw, ny;
    picker_layout ();
    lx = pk.x + 2;
    lw = pk.w - 4;
    ny = pk.y + 2 + pk.lh + 1;
    if (kind == NCG_MOVE)
        return 1;
    if (kind == NCG_WHEELUP || kind == NCG_WHEELDOWN) {
        pk.top += kind == NCG_WHEELUP ? -3 : 3;
        if (pk.top > pk.n - pk.lh)
            pk.top = pk.n - pk.lh;
        if (pk.top < 0)
            pk.top = 0;
        if (pk.sel < pk.top)
            pk.sel = pk.top;
        if (pk.sel >= pk.top + pk.lh)
            pk.sel = pk.top + pk.lh - 1;
        dirty = 1;
        return 1;
    }
    if (row >= pk.y + 2 && row < pk.y + 2 + pk.lh && col >= lx && col < lx + lw) {
        int i = pk.top + row - pk.y - 2;
        if (i < pk.n && kind == NCG_PRESS) {
            long t = now_ms ();
            pk.focus = 0;
            if (i == pk.lastsel && t - pk.lastclick < DOUBLECLICK_MS) {
                pk.sel = i;
                pk.lastclick = 0;
                picker_enter_sel ();
            } else {
                pk.sel = i;
                pk.lastsel = i;
                pk.lastclick = t;
                if (!pk.e[i].dir)
                    entry_set (&pk.name, pk.e[i].name);
            }
            dirty = 1;
        }
        return 1;
    }
    if (kind == NCG_PRESS && row == ny && col >= lx + 6 && col < lx + lw) {
        pk.focus = 1;
        entry_click (&pk.name, col, lx + 6);
        dirty = 1;
        return 1;
    }
    if (kind == NCG_RELEASE && row == pk.btny) {
        if (col >= pk.btnx[0] && col < pk.btnx[0] + 6)
            picker_choose (pk.name.s);
        else if (col >= pk.btnx[1] && col < pk.btnx[1] + 8)
            picker_close (0);
        dirty = 1;
    }
    return 1;
}

/* ---- help -------------------------------------------------------------- */

#define HISTORY 32

static struct
{
    int open;
    struct xshl_line *lines;
    int rows;                   /* text height */
    int top;
    char page[256];
    char hist[HISTORY][256];
    int histtop[HISTORY];
    int nhist;
    int x, y, w, h, tx, ty, tw, th, btny, btnx[3];
    int sline;                  /* the selected link: its line, */
    struct xshl_item *sitem;    /* and item */
    int pressed;                /* button held, or -1 */
    int dragbar;
    int madewidth;
} hp;
static const char *const hbtn[3] = { "Back", "Main", "Close" };

static int
hgetwidth (void *data, int flags, const char *text)
{
    return ulen (text);
}

static void
help_layout (void)
{
    int i, x;
    hp.w = pcols - 2 < 88 ? pcols - 2 : 88;
    if (hp.w < 30)
        hp.w = pcols;
    hp.h = prows - 2;
    if (hp.h < 8)
        hp.h = prows;
    hp.x = (pcols - hp.w) / 2;
    hp.y = (prows - hp.h) / 2;
    hp.tx = hp.x + 3;
    hp.ty = hp.y + 1;
    hp.tw = hp.w - 7;
    hp.th = hp.h - 4;
    if (hp.th < 1)
        hp.th = 1;
    hp.btny = hp.y + hp.h - 2;
    x = hp.x + hp.w - 3;
    for (i = 2; i >= 0; i--) {
        x -= ulen (hbtn[i]) + 2;
        hp.btnx[i] = x;
        x -= 2;
    }
}

static int
help_load (const char *name)
{
    struct xshl_line *l;
    int i;
    help_layout ();
    l = help_make (name, hgetwidth, hp.tw, 1, 1);
    if (!l) {
        name = "main";
        l = help_make (name, hgetwidth, hp.tw, 1, 1);
    }
    if (!l)
        return 0;
    if (hp.lines)
        xshl_free (hp.lines);
    hp.lines = l;
    hp.madewidth = hp.tw;
    snprintf (hp.page, sizeof (hp.page), "%s", name);
    hp.rows = 0;
    for (i = 0; l[i].y >= 0; i++)
        if (l[i].y + 1 > hp.rows)
            hp.rows = l[i].y + 1;
    hp.top = 0;
    hp.sitem = NULL;
    hp.sline = -1;
    hp.pressed = -1;
    dirty = 1;
    return 1;
}

static void
help_clamp (void)
{
    if (hp.top > hp.rows - hp.th)
        hp.top = hp.rows - hp.th;
    if (hp.top < 0)
        hp.top = 0;
}

static void
help_close (void)
{
    if (hp.lines)
        xshl_free (hp.lines);
    hp.lines = NULL;
    hp.open = 0;
    hp.nhist = 0;
    dirty = 1;
}

static void
help_push (void)
{
    if (hp.nhist == HISTORY) {
        memmove (hp.hist, hp.hist + 1, sizeof (hp.hist[0]) * (HISTORY - 1));
        memmove (hp.histtop, hp.histtop + 1, sizeof (hp.histtop[0]) * (HISTORY - 1));
        hp.nhist--;
    }
    snprintf (hp.hist[hp.nhist], sizeof (hp.hist[0]), "%s", hp.page);
    hp.histtop[hp.nhist] = hp.top;
    hp.nhist++;
}

static void
help_follow (const char *link)
{
    char l[256];
    size_t n;
    snprintf (l, sizeof (l), "%s", link);
    n = strlen (l);
    if (n > 4 && !strcmp (l + n - 4, ".cpl")) {
        /* a place: Calm flies there */
        help_close ();
        if (dg.open)
            dialog_cancel ();
        ui_help (l);
        return;
    }
    help_push ();
    if (!help_load (l))
        help_close ();
}

static void
help_back (void)
{
    if (!hp.nhist) {
        help_close ();
        return;
    }
    hp.nhist--;
    if (help_load (hp.hist[hp.nhist])) {
        hp.top = hp.histtop[hp.nhist];
        help_clamp ();
    }
}

static void
help_button (int b)
{
    switch (b) {
        case 0:
            help_back ();
            break;
        case 1:
            if (strcmp (hp.page, "main"))
                help_push (), help_load ("main");
            break;
        case 2:
            help_close ();
            break;
    }
}

void
ncgui_help (const char *name)
{
    close_menus ();
    if (hp.open)
        help_push ();
    else
        hp.nhist = 0;
    if (!help_load (name && *name ? name : "main")) {
        help_close ();
        uih_message (NULL, "No help on that");
        return;
    }
    hp.open = 1;
}

static void
draw_help (void)
{
    int i, r;
    if (hp.madewidth != hp.tw) {        /* resized: wrap the text anew */
        int top = hp.top;
        char page[256];
        snprintf (page, sizeof (page), "%s", hp.page);
        help_load (page);
        hp.top = top;
    }
    help_clamp ();
    box (hp.y, hp.x, hp.h, hp.w, "Calm help");
    for (i = 0; hp.lines[i].y >= 0; i++) {
        struct xshl_item *it;
        int row = hp.lines[i].y - hp.top;
        if (row < 0 || row >= hp.th)
            continue;
        for (it = hp.lines[i].first; it; it = it->next) {
            uint32_t fg = C_TEXT, bg = C_PANEL;
            unsigned st = NCSTYLE_NONE;
            if (it->c.linktext) {
                int s = it == hp.sitem;
                fg = s ? C_SELFG : C_LINK;
                bg = s ? C_SELBG : C_PANEL;
                st = NCSTYLE_UNDERLINE;
            } else if (it->c.flags & (XSHL_BIG | XSHL_RED))
                fg = C_ACCENT, st = NCSTYLE_BOLD;
            else if (it->c.flags & XSHL_EMPH)
                fg = 0xffffff, st = NCSTYLE_BOLD;
            else if (it->c.flags & XSHL_MONOSPACE)
                fg = C_MONO;
            else if (it->c.flags & XSHL_BLACK)
                fg = C_DIM;
            setc (fg, bg, st);
            if (it->x < hp.tw)
                put (hp.ty + row, hp.tx + it->x, it->text, hp.tw - it->x);
        }
    }
    /* scroll bar */
    if (hp.rows > hp.th) {
        int th = hp.th * hp.th / hp.rows, ty;
        if (th < 1)
            th = 1;
        ty = (hp.th - th) * hp.top / (hp.rows - hp.th);
        for (r = 0; r < hp.th; r++) {
            int in = r >= ty && r < ty + th;
            setc (in ? C_BORDER : 0x30364a, C_PANEL, NCSTYLE_NONE);
            putg (hp.ty + r, hp.x + hp.w - 3, in ? G->thumb : G->track);
        }
    }
    setc (C_DIM, C_PANEL, NCSTYLE_NONE);
    if (hp.w > 60)
        put (hp.btny, hp.x + 3, "Tab: next link  Enter: open  Bksp: back", hp.btnx[0] - hp.x - 4);
    for (i = 0; i < 3; i++)
        button (hp.btny, hp.btnx[i], hbtn[i], hp.pressed == i, i == 2);
}

/* the links in reading order, to step through with Tab */
static int
help_link_step (int dir)
{
    int i, found = hp.sitem == NULL;
    struct xshl_item *it;
    struct xshl_item *prev = NULL;
    int prevline = -1;
    if (dir > 0) {
        for (i = 0; hp.lines[i].y >= 0; i++)
            for (it = hp.lines[i].first; it; it = it->next) {
                if (!it->c.linktext)
                    continue;
                if (found && (hp.sitem || hp.lines[i].y >= hp.top)) {
                    hp.sitem = it, hp.sline = i;
                    goto shown;
                }
                if (it == hp.sitem)
                    found = 1;
            }
        hp.sitem = NULL;
        return 0;
    }
    for (i = 0; hp.lines[i].y >= 0; i++)
        for (it = hp.lines[i].first; it; it = it->next) {
            if (!it->c.linktext)
                continue;
            if (it == hp.sitem)
                goto doneback;
            if (!hp.sitem && hp.lines[i].y >= hp.top + hp.th)
                goto doneback;
            prev = it, prevline = i;
        }
  doneback:
    hp.sitem = prev;
    hp.sline = prevline;
    if (!prev)
        return 0;
  shown:
    if (hp.lines[hp.sline].y < hp.top)
        hp.top = hp.lines[hp.sline].y;
    if (hp.lines[hp.sline].y >= hp.top + hp.th)
        hp.top = hp.lines[hp.sline].y - hp.th + 1;
    return 1;
}

static int
help_key (uint32_t id, const ncinput * ni)
{
    help_layout ();
    dirty = 1;
    switch (id) {
        case NCKEY_ESC:
        case 'q':
        case 'c':
        case 'o':
            help_close ();
            break;
        case NCKEY_UP:
        case 'k':
            hp.top--;
            break;
        case NCKEY_DOWN:
        case 'j':
            hp.top++;
            break;
        case NCKEY_PGUP:
        case '-':
            hp.top -= hp.th - 1;
            break;
        case NCKEY_PGDOWN:
        case ' ':
        case '+':
        case 'f':
            hp.top += hp.th - 1;
            break;
        case NCKEY_HOME:
        case 'g':
            hp.top = 0;
            break;
        case NCKEY_END:
        case 'G':
            hp.top = hp.rows;
            break;
        case NCKEY_TAB:
            help_link_step (ni->modifiers & NCKEY_MOD_SHIFT ? -1 : 1);
            break;
        case NCKEY_ENTER:
        case NCKEY_RIGHT:
            if (hp.sitem && hp.sitem->c.linktext)
                help_follow (hp.sitem->c.linktext);
            break;
        case NCKEY_BACKSPACE:
        case NCKEY_LEFT:
        case 'b':
            help_back ();
            break;
        case 'm':
            help_button (1);
            break;
        case 'h':
            help_close ();
            break;
    }
    if (hp.open) {
        help_clamp ();
        /* a selected link scrolled away is dropped */
        if (hp.sitem && (hp.lines[hp.sline].y < hp.top || hp.lines[hp.sline].y >= hp.top + hp.th))
            hp.sitem = NULL;
    }
    return 1;
}

static struct xshl_item *
help_link_at (int col, int row, int *line)
{
    int i, y = hp.top + row - hp.ty, x = col - hp.tx;
    struct xshl_item *it;
    if (row < hp.ty || row >= hp.ty + hp.th)
        return NULL;
    for (i = 0; hp.lines[i].y >= 0; i++)
        if (hp.lines[i].y == y)
            for (it = hp.lines[i].first; it; it = it->next)
                if (it->c.linktext && x >= it->x && x < it->x + it->width) {
                    *line = i;
                    return it;
                }
    return NULL;
}

static int
help_mouse (int kind, int col, int row)
{
    int i, line;
    struct xshl_item *it;
    help_layout ();
    if (kind == NCG_WHEELUP || kind == NCG_WHEELDOWN) {
        hp.top += kind == NCG_WHEELUP ? -3 : 3;
        help_clamp ();
        dirty = 1;
        return 1;
    }
    if (kind == NCG_MOVE) {
        it = help_link_at (col, row, &line);
        if (it && it != hp.sitem)
            hp.sitem = it, hp.sline = line, dirty = 1;
        return 1;
    }
    if (kind == NCG_RELEASE)
        hp.dragbar = 0;
    if ((kind == NCG_PRESS || (kind == NCG_DRAG && hp.dragbar)) && hp.rows > hp.th && (col == hp.x + hp.w - 3 || hp.dragbar)
        && row >= hp.ty && row < hp.ty + hp.th + (hp.dragbar ? 99 : 0)) {
        hp.dragbar = 1;
        hp.top = (row - hp.ty) * (hp.rows - hp.th) / (hp.th > 1 ? hp.th - 1 : 1);
        help_clamp ();
        dirty = 1;
        return 1;
    }
    if (kind == NCG_PRESS && (col < hp.x || col >= hp.x + hp.w || row < hp.y || row >= hp.y + hp.h)) {
        help_close ();
        return 1;
    }
    if (row == hp.btny) {
        for (i = 0; i < 3; i++)
            if (col >= hp.btnx[i] && col < hp.btnx[i] + ulen (hbtn[i]) + 2) {
                if (kind == NCG_PRESS)
                    hp.pressed = i;
                else if (kind == NCG_RELEASE && hp.pressed == i)
                    hp.pressed = -1, help_button (i);
                dirty = 1;
                return 1;
            }
    }
    if (kind == NCG_RELEASE && hp.pressed >= 0)
        hp.pressed = -1, dirty = 1;
    it = help_link_at (col, row, &line);
    if (kind == NCG_PRESS && it)
        hp.sitem = it, hp.sline = line, dirty = 1;
    if (kind == NCG_RELEASE && it && it == hp.sitem)
        help_follow (it->c.linktext);
    return 1;
}

/* ---- what Calm calls to open things ------------------------------------ */

void
ncgui_menu (const char *name)
{
    int i;
    if (dg.open || hp.open)
        return;
    layout_bar ();
    if (!strcmp (name, rootname)) {
        open_bar_menu (0, 1);
        return;
    }
    for (i = 0; i < ntitles; i++)
        if (!strcmp (titles[i]->shortname, name)) {
            open_bar_menu (i, 1);
            return;
        }
    open_popup (name, lastcol >= 0 ? lastcol : pcols / 3, lastrow >= 0 ? lastrow : prows / 3);
}

void
ncgui_refresh (void)
{
    dirty = 1;
}

/* ---- what the driver calls ---------------------------------------------- */

void
ncgui_start (struct notcurses *n)
{
    nc = n;
    utf8 = notcurses_canutf8 (nc);
    G = utf8 ? &gutf8 : &gascii;
    nlv = 0;
    barmode = BAR_HIDDEN;
    barsel = -1;
    sub_at = 0;
    memset (&dg, 0, sizeof (dg));
    memset (&hp, 0, sizeof (hp));
    memset (&pk, 0, sizeof (pk));
    dirty = 1;
}

void
ncgui_stop (void)
{
    if (hp.lines)
        xshl_free (hp.lines);
    hp.lines = NULL;
    picker_free ();
    memset (&hp, 0, sizeof (hp));
    memset (&pk, 0, sizeof (pk));
    if (dg.pending)
        menu_destroydialog (dg.item, dg.pending, uihc);
    memset (&dg, 0, sizeof (dg));
    nlv = 0;
    barmode = BAR_HIDDEN;
    pl = NULL;
    nc = NULL;
}

void
ncgui_setplane (struct ncplane *plane, int rows, int cols)
{
    pl = plane;
    prows = rows;
    pcols = cols;
    dirty = 1;
}

int
ncgui_barrows (void)
{
    return baron ? 1 : 0;
}

void
ncgui_setbar (int on)
{
    baron = on != 0;
    dirty = 1;
}

int
ncgui_modal (void)
{
    return nlv || dg.open || hp.open || pk.open;
}

int
ncgui_visible (void)
{
    return ncgui_modal () || barmode != BAR_HIDDEN;
}

int
ncgui_key (uint32_t id, const ncinput * ni)
{
    if (!pl)
        return 0;
    if (hp.open)
        return help_key (id, ni);
    if (pk.open)
        return picker_key (id, ni);
    if (dg.open)
        return dialog_key (id, ni);
    if (nlv)
        return menu_key (id, ni);
    if (id == NCKEY_ESC || id == NCKEY_F10) {
        open_bar_menu (0, 1);
        return 1;
    }
    if ((ni->modifiers & NCKEY_MOD_ALT) && id < 128 && isalnum (id)) {
        int mn[MAXTITLES], i;
        layout_bar ();
        mnemonics (titles, ntitles, mn, 0);
        for (i = 0; i < ntitles; i++)
            if (mn[i] >= 0 && tolower ((unsigned char) titles[i]->name[mn[i]]) == tolower (id)) {
                open_bar_menu (i, 1);
                return 1;
            }
    }
    return 0;
}

int
ncgui_mouse (int kind, int button, int col, int row)
{
    if (!pl)
        return 0;
    if (kind != NCG_WHEELUP && kind != NCG_WHEELDOWN)
        lastcol = col, lastrow = row;
    if (hp.open)
        return help_mouse (kind, col, row);
    if (pk.open)
        return picker_mouse (kind, col, row);
    if (dg.open)
        return dialog_mouse (kind, col, row);
    if (BARSHOWN)
        return menu_mouse (kind, col, row);
    return 0;
}

int
ncgui_timeout (void)
{
    long t = 0, n = now_ms ();
    if (sub_at)
        t = sub_at;
    if (!t)
        return -1;
    return t > n ? (int) (t - n) : 0;
}

void
ncgui_tick (void)
{
    long n = now_ms ();
    if (sub_at && n >= sub_at) {
        sub_at = 0;
        if (sub_level < nlv && lv[sub_level].sel == sub_item)
            open_sub (sub_level, sub_item, 0);
    }
}

int
ncgui_draw (int force)
{
    int L;
    if (!pl || (!dirty && !force))
        return 0;
    dirty = 0;
    ncplane_erase (pl);
    if (BARSHOWN || nlv) {
        layout_menus ();
        if (nlv) {
            char h[128];
            snprintf (h, sizeof (h), "%s move   Enter choose   Esc close   F1 help", lv[0].popup ? G->updown : G->arrows);
            hint (h);
        }
        if (BARSHOWN)
            draw_bar ();
        for (L = 0; L < nlv; L++)
            draw_level (L);
    }
    if (dg.open) {
        dialog_layout ();
        if (!pk.open && !hp.open)
            hint ("Tab next   Enter OK   Esc cancel   F1 help");
        draw_dialog ();
    }
    if (pk.open) {
        if (!hp.open)
        {
            char h[128];
            snprintf (h, sizeof (h), "Enter open   %s parent folder   Tab name   Esc cancel", G->left);
            hint (h);
        }
        draw_picker ();
    }
    if (hp.open) {
        help_layout ();
        draw_help ();
    }
    return 1;
}

