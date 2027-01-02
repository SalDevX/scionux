/* app.c: a window's app by name, from the desktop files, for the bar and the
 * app menu. Needs gio-unix-2.0. */
#include <gio/gio.h>
#include <gio/gdesktopappinfo.h>
#include <stdio.h>
#include <string.h>

#include "scionux.h"

static GList *apps;
static gint64 readat;

static int
same(const char *a, const char *b)
{
	return a && b && *a && *b && !g_ascii_strcasecmp(a, b);
}

/* The entry whose StartupWMClass is name, or else the one called name.desktop
 * (or org.example.name.desktop). */
static GAppInfo *
byname(const char *name)
{
	GList *l;

	for (l = apps; l; l = l->next)
		if (same(g_desktop_app_info_get_startup_wm_class(l->data), name))
			return l->data;
	for (l = apps; l; l = l->next) {
		const char *id = g_app_info_get_id(l->data);
		char base[256], *dot;

		if (!id)
			continue;
		snprintf(base, sizeof base, "%.*s", (int)(strlen(id) - (g_str_has_suffix(id, ".desktop") ? 8 : 0)), id);
		if (same(base, name) || ((dot = strrchr(base, '.')) && same(dot + 1, name)))
			return l->data;
	}
	return NULL;
}

void
dv_appname(const char *instance, const char *class, char *out, size_t size)
{
	GAppInfo *a = NULL;
	const char *s;
	int try;

	/* The instance first, as the dock does: it is the more particular. Apps
	 * installed since are found by reading the files again, at most every
	 * half minute. */
	for (try = 0; try < 2 && !a; try++) {
		if (!apps || try) {
			if (apps && g_get_monotonic_time() - readat < 30 * G_USEC_PER_SEC)
				break;
			g_list_free_full(apps, g_object_unref);
			apps = g_app_info_get_all();
			readat = g_get_monotonic_time();
		}
		if (!(a = byname(instance)))
			a = byname(class);
	}
	if (a) {
		g_strlcpy(out, g_app_info_get_name(a), size);
		return;
	}
	s = class && *class ? class : instance ? instance : "";
	/* org.example.Name: the last part; a file's name (tool.py) stays whole */
	if (strchr(s, '.') != strrchr(s, '.') && strrchr(s, '.')[1])
		s = strrchr(s, '.') + 1;
	g_strlcpy(out, s, size);
	if (size && *out)
		*out = g_ascii_toupper(*out);
}
