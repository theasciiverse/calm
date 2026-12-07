/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * The menu registry: the items of every menu, found by menu and position,
 * by short name or by key, in the manner of XaoS's src/util/xmenu.c.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "menu.h"

#define MAXGROUPS 64
static struct
{
    const menuitem *items;
    int n;
} groups[MAXGROUPS];
static int ngroups;

void
menu_add (const menuitem * items, int n)
{
    if (ngroups < MAXGROUPS) {
        groups[ngroups].items = items;
        groups[ngroups].n = n;
        ngroups++;
    }
}

void
menu_remove (const menuitem * items)
{
    int i;
    for (i = 0; i < ngroups; i++)
        if (groups[i].items == items) {
            memmove (groups + i, groups + i + 1, (ngroups - i - 1) * sizeof (*groups));
            ngroups--;
            return;
        }
}

const menuitem *
menu_item (const char *menu, int i)
{
    int g, k;
    for (g = 0; g < ngroups; g++)
        for (k = 0; k < groups[g].n; k++) {
            const menuitem *it = &groups[g].items[k];
            if (!(it->flags & MENUFLAG_NOMENU) && !strcmp (it->menuname, menu) && !i--)
                return it;
        }
    return NULL;
}

int
menu_enabled (const menuitem * it, struct uih_context *c)
{
    (void) c;
    return it->control ? it->control (it) : 0;
}

const char *
menu_fullname (const char *menu)
{
    int g, k;
    for (g = 0; g < ngroups; g++)
        for (k = 0; k < groups[g].n; k++) {
            const menuitem *it = &groups[g].items[k];
            if (it->type == MENU_SUBMENU && it->shortname && !strcmp (it->shortname, menu))
                return it->name;
        }
    return menu;
}

const menuitem *
menu_findcommand (const char *shortname)
{
    int g, k;
    for (g = 0; g < ngroups; g++)
        for (k = 0; k < groups[g].n; k++) {
            const menuitem *it = &groups[g].items[k];
            if (it->shortname && !strcmp (it->shortname, shortname))
                return it;
        }
    return NULL;
}

const menuitem *
menu_findkey (int key)
{
    int g, k;
    for (g = 0; g < ngroups; g++)
        for (k = 0; k < groups[g].n; k++) {
            const menuitem *it = &groups[g].items[k];
            if (it->key && (unsigned char) it->key[0] == key && !it->key[1] && it->type != MENU_SEPARATOR)
                return it;
        }
    return NULL;
}

const menudialog *
menu_getdialog (struct uih_context *c, const menuitem * it)
{
    (void) c;
    if (it->dialog)
        return it->dialog (it);
    return (const menudialog *) it->pparam;
}

void
menu_destroydialog (const menuitem * it, dialogparam * p, struct uih_context *c)
{
    const menudialog *d = menu_getdialog (c, it);
    int i;
    if (!p)
        return;
    for (i = 0; d && d[i].question; i++)
        if (d[i].type == DIALOG_STRING || d[i].type == DIALOG_KEYSTRING || d[i].type == DIALOG_IFILE || d[i].type == DIALOG_OFILE)
            free (p[i].dstring);
    free (p);
}

number_t
ui_getfloat (const char *s)
{
    return strtod (s, NULL);
}

char *
ui_getfile (const char *base, const char *ext)
{
    static char name[512];
    struct stat st;
    int i;
    for (i = 1; i < 10000; i++) {
        snprintf (name, sizeof (name), "%s%i%s", base, i, ext);
        if (stat (name, &st))
            break;
    }
    return name;
}

char *
mystrdup (const char *s)
{
    return strdup (s ? s : "");
}
