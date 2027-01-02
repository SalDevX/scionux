/* menu.c: an app's menu, read over D-Bus into the card's rows. There are two
 * kinds, and the card doesn't know which it shows:
 *
 *   - a dbusmenu (com.canonical.dbusmenu: Qt, Chromium's family, Electron),
 *     read whole with GetLayout and again when it says it changed;
 *   - GTK's (org.gtk.Menus and org.gtk.Actions), the menus as GMenuModels
 *     and the actions behind them as action groups, each read by GIO as it
 *     is looked at. GTK 3's ordinary menu bars come this way too, through
 *     appmenu-gtk-module ("unity." actions).
 *
 * Nothing is polled: every change either sends ends in one call of changed. */
#include <string.h>

#include "menu.h"

#define MENUIFACE "com.canonical.dbusmenu"
#define MAXGROUPS 8
#define MAXDEPTH  8

static GDBusConnection *bus;
static void (*changed)(void);
static guint changedid;

static char *dname, *dpath;            /* the dbusmenu */
static GVariant *layout;               /* (ia{sv}av), its root */
static int asking, askagain;

static GMenuModel *menubar, *appmenu;
static GPtrArray *watched;             /* the models followed */
static struct { char *prefix; GActionGroup *g; } groups[MAXGROUPS];
static int ngroups;

static gboolean
tell(gpointer data)
{
	changedid = 0;
	changed();
	return G_SOURCE_REMOVE;
}

static void
touch(void)
{
	if (!changedid)
		changedid = g_timeout_add(10, tell, NULL);
}

/* ------------------------------------------------------------------- rows */

void
menu_freerow(Row *r)
{
	g_free(r->label);
	g_free(r->accel);
	g_free(r->path);
	g_free(r->action);
	g_free(r->subaction);
	g_clear_object(&r->model);
	g_clear_pointer(&r->target, g_variant_unref);
	g_free(r);
}

Row *
menu_copyrow(const Row *r)
{
	Row *c = g_new(Row, 1);

	*c = *r;
	c->label = g_strdup(r->label);
	c->accel = g_strdup(r->accel);
	c->path = g_strdup(r->path);
	c->action = g_strdup(r->action);
	c->subaction = g_strdup(r->subaction);
	if (c->model)
		g_object_ref(c->model);
	if (c->target)
		g_variant_ref(c->target);
	return c;
}

GPtrArray *
menu_newrows(void)
{
	return g_ptr_array_new_with_free_func((GDestroyNotify)menu_freerow);
}

Row *
menu_addrow(GPtrArray *rows, int kind, int src, const char *label)
{
	Row *r = g_new0(Row, 1);

	r->kind = kind;
	r->src = src;
	r->label = g_strdup(label);
	r->enabled = 1;
	g_ptr_array_add(rows, r);
	return r;
}

/* A line between two groups: never first, last or twice. */
static void
separate(GPtrArray *rows)
{
	if (rows->len && ((Row *)rows->pdata[rows->len - 1])->kind != R_SEP)
		menu_addrow(rows, R_SEP, S_WIN, NULL);
}

static void
trim(GPtrArray *rows)
{
	if (rows->len && ((Row *)rows->pdata[rows->len - 1])->kind == R_SEP)
		g_ptr_array_remove_index(rows, rows->len - 1);
}

/* A label without its mnemonic's underscore ("__" is one underscore). */
static char *
plain(const char *l)
{
	GString *s = g_string_new(NULL);

	for (; *l; l++) {
		if (*l == '_' && *++l == '\0')
			break;
		g_string_append_c(s, *l == '\n' || *l == '\t' ? ' ' : *l);
	}
	return g_string_free(s, FALSE);
}

static char *
keyname(const char *k)
{
	static const char *const names[][2] = {
		{ "Control", "Ctrl" }, { "Primary", "Ctrl" }, { "Mod1", "Alt" }, { "Return", "Enter" },
		{ "plus", "+" }, { "minus", "-" }, { "equal", "=" }, { "comma", "," }, { "period", "." },
		{ "slash", "/" }, { "question", "?" }, { "space", "Space" }, { "Page_Up", "Page Up" },
		{ "Page_Down", "Page Down" }, { "bracketleft", "[" }, { "bracketright", "]" },
		{ "backslash", "\\" }, { "semicolon", ";" }, { "apostrophe", "'" }, { "grave", "`" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(names); i++)
		if (!g_ascii_strcasecmp(k, names[i][0]))
			return g_strdup(names[i][1]);
	return k[0] && !k[1] ? g_ascii_strup(k, 1) : g_strdup(k);
}

/* GTK's "<Primary><Shift>n" as "Ctrl+Shift+N". */
static char *
accelname(const char *a)
{
	GString *s = g_string_new(NULL);
	const char *end;
	char *k, *n;

	while (*a) {
		if (*a == '<' && (end = strchr(a, '>'))) {
			k = g_strndup(a + 1, end - a - 1);
			a = end + 1;
		} else {
			k = g_strdup(a);
			a += strlen(a);
		}
		n = keyname(k);
		g_string_append_printf(s, "%s%s", s->len ? "+" : "", n);
		g_free(k);
		g_free(n);
	}
	return g_string_free(s, FALSE);
}

/* --------------------------------------------------------------- dbusmenu */

static void askforlayout(void);

static void
gotlayout(GObject *src, GAsyncResult *res, gpointer data)
{
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);

	asking = 0;
	if (r) {
		g_clear_pointer(&layout, g_variant_unref);
		layout = g_variant_get_child_value(r, 1);
		g_variant_unref(r);
		touch();
	}
	if (askagain) {
		askagain = 0;
		askforlayout();
	}
}

static void
askforlayout(void)
{
	if (asking) {
		askagain = 1;
		return;
	}
	asking = 1;
	g_dbus_connection_call(bus, dname, dpath, MENUIFACE, "GetLayout",
		g_variant_new("(ii@as)", 0, -1, g_variant_new_strv(NULL, 0)),
		G_VARIANT_TYPE("(u(ia{sv}av))"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, gotlayout, NULL);
}

static void
dsignal(GDBusConnection *c, const char *sender, const char *path, const char *iface,
        const char *signal, GVariant *args, gpointer data)
{
	if (!strcmp(signal, "LayoutUpdated") || !strcmp(signal, "ItemsPropertiesUpdated"))
		askforlayout();
}

static void
toldopen(GObject *src, GAsyncResult *res, gpointer data)
{
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	gboolean update = FALSE;

	if (!r)
		return;
	g_variant_get(r, "(b)", &update);
	g_variant_unref(r);
	if (update)
		askforlayout();
}

static void
devent(int id, const char *what, guint32 time)
{
	g_dbus_connection_call(bus, dname, dpath, MENUIFACE, "Event",
		g_variant_new("(isvu)", id, what, g_variant_new_int32(0), time),
		NULL, G_DBUS_CALL_FLAGS_NONE, 3000, NULL, NULL, NULL);
}

static void
abouttoshow(int id)
{
	g_dbus_connection_call(bus, dname, dpath, MENUIFACE, "AboutToShow", g_variant_new("(i)", id),
		G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, toldopen, NULL);
}

void
menu_dbus(const char *name, const char *path)
{
	dname = g_strdup(name);
	dpath = g_strdup(path);
	g_dbus_connection_signal_subscribe(bus, name, MENUIFACE, NULL, path, NULL,
		G_DBUS_SIGNAL_FLAGS_NONE, dsignal, NULL, NULL);
	abouttoshow(0);
	askforlayout();
}

/* The node with this id under node, a reference to it, or NULL. */
static GVariant *
findnode(GVariant *node, int id)
{
	GVariant *kids, *v, *kid, *found = NULL;
	gint32 nid;
	gsize i;

	g_variant_get_child(node, 0, "i", &nid);
	if (nid == id)
		return g_variant_ref(node);
	kids = g_variant_get_child_value(node, 2);
	for (i = 0; i < g_variant_n_children(kids) && !found; i++) {
		v = g_variant_get_child_value(kids, i);
		kid = g_variant_get_variant(v);
		if (g_variant_is_of_type(kid, G_VARIANT_TYPE("(ia{sv}av)")))
			found = findnode(kid, id);
		g_variant_unref(kid);
		g_variant_unref(v);
	}
	g_variant_unref(kids);
	return found;
}

static char *
shortcut(GVariant *props)
{
	GVariant *all, *one;
	GString *s;
	const char *k;
	char *n;
	gsize i;

	if (!(all = g_variant_lookup_value(props, "shortcut", G_VARIANT_TYPE("aas"))))
		return NULL;
	s = g_string_new(NULL);
	if (g_variant_n_children(all)) {
		one = g_variant_get_child_value(all, 0);
		for (i = 0; i < g_variant_n_children(one); i++) {
			g_variant_get_child(one, i, "&s", &k);
			n = keyname(k);
			g_string_append_printf(s, "%s%s", s->len ? "+" : "", n);
			g_free(n);
		}
		g_variant_unref(one);
	}
	g_variant_unref(all);
	return g_string_free(s, FALSE);
}

static void
drows(GPtrArray *rows, GVariant *node)
{
	GVariant *kids = g_variant_get_child_value(node, 2), *v, *kid, *props, *sub;
	gsize i;

	for (i = 0; i < g_variant_n_children(kids); i++) {
		gboolean visible = TRUE, enabled = TRUE;
		const char *type = NULL, *label = NULL, *display = NULL, *toggle = NULL;
		gint32 id, state = 0;
		char *l;
		Row *r;

		v = g_variant_get_child_value(kids, i);
		kid = g_variant_get_variant(v);
		g_variant_unref(v);
		if (!g_variant_is_of_type(kid, G_VARIANT_TYPE("(ia{sv}av)"))) {
			g_variant_unref(kid);
			continue;
		}
		g_variant_get(kid, "(i@a{sv}@av)", &id, &props, &sub);
		g_variant_lookup(props, "visible", "b", &visible);
		g_variant_lookup(props, "enabled", "b", &enabled);
		g_variant_lookup(props, "type", "&s", &type);
		g_variant_lookup(props, "label", "&s", &label);
		g_variant_lookup(props, "children-display", "&s", &display);
		g_variant_lookup(props, "toggle-type", "&s", &toggle);
		g_variant_lookup(props, "toggle-state", "i", &state);
		if (visible && type && !strcmp(type, "separator")) {
			separate(rows);
		} else if (visible && label && *label) {
			l = plain(label);
			r = menu_addrow(rows, g_variant_n_children(sub) || (display && !strcmp(display, "submenu"))
				? R_SUB : R_ITEM, S_DBUS, l);
			g_free(l);
			r->id = id;
			r->enabled = enabled;
			r->accel = shortcut(props);
			r->toggle = !toggle || !*toggle ? T_NONE : !strcmp(toggle, "radio") ? T_RADIO : T_CHECK;
			r->on = state == 1;
		}
		g_variant_unref(props);
		g_variant_unref(sub);
		g_variant_unref(kid);
	}
	g_variant_unref(kids);
}

/* -------------------------------------------------------------------- GTK */

static void
itemschanged(GMenuModel *m, int at, int removed, int added, gpointer data)
{
	touch();
}

/* Follows m, which is also what has GIO read it. */
static void
follow(GMenuModel *m)
{
	if (g_ptr_array_find(watched, m, NULL))
		return;
	g_ptr_array_add(watched, g_object_ref(m));
	g_signal_connect(m, "items-changed", G_CALLBACK(itemschanged), NULL);
}

static void
addgroup(const char *prefix, GActionGroup *g)
{
	static const char *const signals[] = { "action-added", "action-removed",
		"action-enabled-changed", "action-state-changed" };
	guint i;

	if (ngroups == MAXGROUPS)
		return;
	groups[ngroups].prefix = g_strdup(prefix);
	groups[ngroups++].g = g;
	for (i = 0; i < G_N_ELEMENTS(signals); i++)
		g_signal_connect_swapped(g, signals[i], G_CALLBACK(touch), NULL);
	g_strfreev(g_action_group_list_actions(g));   /* has GIO read it */
}

void
menu_group(const char *prefix, const char *name, const char *path)
{
	addgroup(prefix, G_ACTION_GROUP(g_dbus_action_group_get(bus, name, path)));
}

void
menu_gtk(const char *name, const char *bar, const char *app)
{
	if (bar) {
		menubar = G_MENU_MODEL(g_dbus_menu_model_get(bus, name, bar));
		follow(menubar);
		g_menu_model_get_n_items(menubar);
	}
	if (app) {
		appmenu = G_MENU_MODEL(g_dbus_menu_model_get(bus, name, app));
		follow(appmenu);
		g_menu_model_get_n_items(appmenu);
	}
}

/* The group an action "win.close" is in, and its name there. */
static GActionGroup *
groupof(const char *action, const char **name)
{
	const char *dot = action ? strchr(action, '.') : NULL;
	int i;

	for (i = 0; dot && i < ngroups; i++)
		if (strlen(groups[i].prefix) == (size_t)(dot - action)
			&& !strncmp(groups[i].prefix, action, dot - action)) {
			*name = dot + 1;
			return groups[i].g;
		}
	return NULL;
}

static void
gitem(GPtrArray *rows, GMenuModel *m, int i, const char *label)
{
	GMenuModel *sub = g_menu_model_get_item_link(m, i, G_MENU_LINK_SUBMENU);
	char *action = NULL, *accel = NULL, *hidden = NULL, *l = plain(label);
	const char *name;
	const GVariantType *stype;
	gboolean enabled = FALSE, there = FALSE;
	GVariant *state = NULL;
	GActionGroup *g;
	Row *r;

	g_menu_model_get_item_attribute(m, i, "action", "s", &action);
	g_menu_model_get_item_attribute(m, i, "accel", "s", &accel);
	g_menu_model_get_item_attribute(m, i, "hidden-when", "s", &hidden);
	r = menu_addrow(rows, sub ? R_SUB : R_ITEM, S_GTK, l);
	g_free(l);
	r->model = sub;
	r->accel = accel ? accelname(accel) : NULL;
	r->target = g_menu_model_get_item_attribute_value(m, i, "target", NULL);
	g_menu_model_get_item_attribute(m, i, "submenu-action", "s", &r->subaction);
	if (sub)
		follow(sub);
	if (action && (g = groupof(action, &name)))
		there = g_action_group_query_action(g, name, &enabled, NULL, &stype, NULL, &state);
	r->enabled = sub ? (!action || !there || enabled) : enabled;
	if (state && g_variant_is_of_type(state, G_VARIANT_TYPE_BOOLEAN) && !r->target) {
		r->toggle = T_CHECK;
		r->on = g_variant_get_boolean(state);
	} else if (state && r->target) {
		r->toggle = T_RADIO;
		r->on = g_variant_equal(state, r->target);
	}
	if (sub)
		r->toggle = T_NONE;
	r->action = action;
	if (hidden && ((!strcmp(hidden, "action-missing") && !there)
		|| (!strcmp(hidden, "action-disabled") && !enabled)))
		g_ptr_array_remove_index(rows, rows->len - 1);
	g_free(hidden);
	g_clear_pointer(&state, g_variant_unref);
}

static void
grows(GPtrArray *rows, GMenuModel *m, int depth)
{
	int i, n = g_menu_model_get_n_items(m);
	GMenuModel *section;
	char *label;

	follow(m);
	for (i = 0; i < n; i++) {
		label = NULL;
		g_menu_model_get_item_attribute(m, i, "label", "s", &label);
		if ((section = g_menu_model_get_item_link(m, i, G_MENU_LINK_SECTION))) {
			separate(rows);
			if (label && *label && g_menu_model_get_n_items(section)) {
				char *l = plain(label);

				menu_addrow(rows, R_HEAD, S_GTK, l);
				g_free(l);
			}
			if (depth < MAXDEPTH)
				grows(rows, section, depth + 1);
			separate(rows);
			g_object_unref(section);
		} else if (label && *label) {
			gitem(rows, m, i, label);
		}
		g_free(label);
	}
}

/* ------------------------------------------------------------ either kind */

void
menu_init(GDBusConnection *b, void (*fn)(void))
{
	bus = b;
	changed = fn;
	watched = g_ptr_array_new();
}

int
menu_pending(void)
{
	return dname || menubar || appmenu;
}

int
menu_loaded(void)
{
	GPtrArray *rows = menu_newrows();
	int n;

	menu_top(rows, "");
	n = rows->len;
	g_ptr_array_unref(rows);
	return n > 0;
}

void
menu_top(GPtrArray *rows, const char *appname)
{
	Row *r;

	if (appmenu && g_menu_model_get_n_items(appmenu)) {
		r = menu_addrow(rows, R_SUB, S_GTK, appname);
		r->model = g_object_ref(appmenu);
	}
	if (menubar)
		grows(rows, menubar, 0);
	trim(rows);
	if (!rows->len && layout) {
		drows(rows, layout);
		trim(rows);
	}
}

void
menu_sub(GPtrArray *rows, const Row *of)
{
	GVariant *node;

	if (of->src == S_DBUS && layout && (node = findnode(layout, of->id))) {
		drows(rows, node);
		g_variant_unref(node);
	} else if (of->src == S_GTK && of->model) {
		grows(rows, of->model, 0);
	}
	trim(rows);
}

/* Takes rows' items into out, going into their submenus. */
static void
gather(GPtrArray *out, GPtrArray *rows, const char *path, int depth)
{
	guint i;

	for (i = 0; i < rows->len; i++) {
		Row *r = rows->pdata[i], *c;

		if (r->kind == R_ITEM) {
			c = menu_copyrow(r);
			g_free(c->path);
			c->path = g_strdup(path);
			g_ptr_array_add(out, c);
		} else if (r->kind == R_SUB && depth < MAXDEPTH) {
			GPtrArray *in = menu_newrows();
			char *p = g_strdup_printf("%s%s%s", path, *path ? " › " : "", r->label);

			menu_sub(in, r);
			gather(out, in, p, depth + 1);
			g_free(p);
			g_ptr_array_unref(in);
		}
	}
}

void
menu_all(GPtrArray *out, const char *appname)
{
	GPtrArray *rows = menu_newrows();

	menu_top(rows, appname);
	gather(out, rows, "", 0);
	g_ptr_array_unref(rows);
}

/* A menu filled in only as it opens is told so, each in its own way. */
void
menu_opened(const Row *r, int open)
{
	const char *name;
	GActionGroup *g;

	if (r->src == S_DBUS) {
		if (open)
			abouttoshow(r->id);
		devent(r->id, open ? "opened" : "closed", 0);
	} else if (r->src == S_GTK && (g = groupof(r->subaction, &name))) {
		g_action_group_change_action_state(g, name, g_variant_new_boolean(open));
	}
}

/* Runs it, and waits only until the request has been sent. */
void
menu_activate(const Row *r, guint32 time)
{
	const char *name;
	GActionGroup *g;

	if (r->src == S_DBUS)
		devent(r->id, "clicked", time);
	else if (r->src == S_GTK && (g = groupof(r->action, &name)))
		g_action_group_activate_action(g, name, r->target);
	if (bus)
		g_dbus_connection_flush_sync(bus, NULL, NULL);
}

/* ------------------------------------------------------------------- demo */

static void
demoact(GSimpleAction *a, GVariant *arg, gpointer data)
{
	char *t = arg ? g_variant_print(arg, FALSE) : NULL;

	g_print("%s%s%s\n", g_action_get_name(G_ACTION(a)), t ? " " : "", t ? t : "");
	g_free(t);
}

/* An invented editor's menu, its choices printed. */
void
menu_demo(void)
{
	static const struct { const char *menu, *label, *action, *accel; } items[] = {
		{ "_File", "_New", "new", "<Primary>n" }, { "_File", "_Open…", "open", "<Primary>o" },
		{ "_File", NULL, NULL, NULL },
		{ "_File", "_Save", "save", "<Primary>s" }, { "_File", "Save _As…", "save-as", "<Primary><Shift>s" },
		{ "_File", NULL, NULL, NULL }, { "_File", "_Quit", "quit", "<Primary>q" },
		{ "_Edit", "_Undo", "undo", "<Primary>z" }, { "_Edit", "_Redo", "redo", "<Primary><Shift>z" },
		{ "_Edit", NULL, NULL, NULL },
		{ "_Edit", "Cu_t", "cut", "<Primary>x" }, { "_Edit", "_Copy", "copy", "<Primary>c" },
		{ "_Edit", "_Paste", "paste", "<Primary>v" },
		{ "_View", "_Line Numbers", "lines", NULL }, { "_View", "_Wrap Text", "wrap", NULL },
		{ "_View", NULL, NULL, NULL },
		{ "_View", "Small", "size::small", NULL }, { "_View", "Normal", "size::normal", NULL },
		{ "_View", "Large", "size::large", NULL },
		{ "_Help", "_Keyboard Shortcuts", "keys", "<Primary>question" }, { "_Help", "_About", "about", NULL },
	};
	GSimpleActionGroup *g = g_simple_action_group_new();
	GMenu *bar = g_menu_new(), *menu = NULL, *section = NULL;
	const char *last = "";
	guint i;

	for (i = 0; i < G_N_ELEMENTS(items); i++) {
		char *name, *full;
		GMenuItem *it;
		GSimpleAction *a;

		if (strcmp(last, items[i].menu)) {
			menu = g_menu_new();
			g_menu_append_submenu(bar, items[i].menu, G_MENU_MODEL(menu));
			last = items[i].menu;
			section = NULL;
		}
		if (!items[i].label || !section) {
			section = g_menu_new();
			g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
		}
		if (!items[i].label)
			continue;
		full = g_strdup_printf("win.%s", items[i].action);
		it = g_menu_item_new(items[i].label, full);
		if (items[i].accel)
			g_menu_item_set_attribute(it, "accel", "s", items[i].accel);
		g_menu_append_item(section, it);
		name = g_strndup(items[i].action, strcspn(items[i].action, ":"));
		if (!g_action_map_lookup_action(G_ACTION_MAP(g), name)) {
			if (!strcmp(name, "size"))
				a = g_simple_action_new_stateful(name, G_VARIANT_TYPE_STRING, g_variant_new_string("normal"));
			else if (!strcmp(name, "lines") || !strcmp(name, "wrap"))
				a = g_simple_action_new_stateful(name, NULL, g_variant_new_boolean(*name == 'l'));
			else
				a = g_simple_action_new(name, NULL);
			g_simple_action_set_enabled(a, strcmp(name, "redo") != 0);
			g_signal_connect(a, "activate", G_CALLBACK(demoact), NULL);
			g_action_map_add_action(G_ACTION_MAP(g), G_ACTION(a));
		}
		g_free(name);
		g_free(full);
	}
	menubar = G_MENU_MODEL(bar);
	addgroup("win", G_ACTION_GROUP(g));
}
