/*
 *     Calm, a real-time 3D fractal explorer for the terminal
 *
 * Menus and dialogs, described the way XaoS describes them (its
 * src/include/xmenu.h, cut down): items in named menus, each a command,
 * a submenu or a dialog, with a key, a checkbox or a radio button. The
 * menu bar, dropdowns and dialog boxes that show them are XaoS's
 * Notcurses ones (gui.c).
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */
#ifndef MENU_H
#define MENU_H

typedef double number_t;
struct uih_context;             /* XaoS's; Calm has none, it stays NULL */

typedef union
{
    char *dstring;
    int dint;
    number_t number;
    number_t dcoord[2];
    char *dpath;
    void *dummy;
} dialogparam;

typedef struct dialog
{
    const char *question;
    int type;
    int defint;
    const char *defstr;
    number_t deffloat;
    number_t deffloat2;
} menudialog;

#define DIALOG_INT 1
#define DIALOG_FLOAT 2
#define DIALOG_STRING 3
#define DIALOG_KEYSTRING 4
#define DIALOG_IFILE 5
#define DIALOG_OFILE 6
#define DIALOG_CHOICE 7
#define DIALOG_ONOFF 8
#define DIALOG_COORD 9

struct menuitem;
typedef void (*menufunc) (const struct menuitem *, dialogparam *);
typedef struct menuitem
{
    const char *menuname;
    const char *key;
    const char *name;
    const char *shortname;
    int type;
    int flags;
    menufunc function;
    int iparam;
    const void *pparam;
    int (*control) (const struct menuitem *);
    const menudialog *(*dialog) (const struct menuitem *);
} menuitem;

#define MENU_NOPARAM 1
#define MENU_SUBMENU 2
#define MENU_INT     3
#define MENU_STRING  4
#define MENU_DIALOG  6
#define MENU_CUSTOMDIALOG  7
#define MENU_SEPARATOR 8

#define MENUFLAG_CHECKBOX 1
#define MENUFLAG_RADIO 2
#define MENUFLAG_NOMENU 4       /* a command, in no menu */

/* adds n items, kept by pointer; menu_remove takes them out again */
void menu_add (const menuitem * items, int n);
void menu_remove (const menuitem * items);
/* item i of a menu, NULL past its end */
const menuitem *menu_item (const char *menu, int i);
int menu_enabled (const menuitem * it, struct uih_context *c);
/* a menu's name, as its item in the menu above says it */
const char *menu_fullname (const char *menu);
const menuitem *menu_findcommand (const char *shortname);
const menuitem *menu_findkey (int key);
const menudialog *menu_getdialog (struct uih_context *c, const menuitem * it);
void menu_destroydialog (const menuitem * it, dialogparam * p, struct uih_context *c);

/* what gui.c calls back (tui.c) */
void ui_menuactivate (const menuitem * it, dialogparam * p);
void ui_help (const char *page);
void ui_menu (const char *menu);
void uih_message (struct uih_context *c, const char *msg);

number_t ui_getfloat (const char *s);
/* a file name not taken yet: base1.ext, base2.ext ... */
char *ui_getfile (const char *base, const char *ext);
char *mystrdup (const char *s);
#endif
