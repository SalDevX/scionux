/* menu.h: an app's menu as the card shows it, wherever it comes from. */
#ifndef MENU_H
#define MENU_H

#include <gio/gio.h>

enum { R_ITEM, R_SUB, R_SEP, R_HEAD };
enum { S_DBUS, S_GTK, S_WIN };              /* who a row belongs to */
enum { T_NONE, T_CHECK, T_RADIO };

typedef struct {
	int kind, src;
	char *label, *accel, *path;         /* path: the menus it's in, for a search */
	int toggle, on, enabled;
	int id;                             /* dbusmenu's id, or the window action */
	int arg;                            /* a window action's workspace */
	GMenuModel *model;                  /* a GTK submenu */
	char *action, *subaction;           /* GTK's, with its prefix */
	GVariant *target;
} Row;

/* Where the menu comes from; changed runs (once a burst) when it changes. */
void menu_init(GDBusConnection *bus, void (*changed)(void));
void menu_dbus(const char *name, const char *path);
void menu_gtk(const char *name, const char *menubar, const char *appmenu);
void menu_group(const char *prefix, const char *name, const char *path);
void menu_demo(void);
int menu_pending(void);                     /* an app's menu is being read */
int menu_loaded(void);                      /* there is something to show */

/* Rows, each a Row * the array owns. */
GPtrArray *menu_newrows(void);
Row *menu_addrow(GPtrArray *rows, int kind, int src, const char *label);
void menu_top(GPtrArray *rows, const char *appname);
void menu_sub(GPtrArray *rows, const Row *of);
void menu_all(GPtrArray *rows, const char *appname);   /* every item, for a search */
Row *menu_copyrow(const Row *r);
void menu_freerow(Row *r);

void menu_opened(const Row *r, int open);   /* a submenu is shown, or left */
void menu_activate(const Row *r, guint32 time);

int registrar(void);                        /* registrar.c: the daemon */

#endif
