/* libscionux: the theme. No X here. */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scionux.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

const char *
dv_themedir(void)
{
	static char dir[PATH_MAX];
	const char *home = getenv("HOME");

	if (!*dir)
		snprintf(dir, sizeof dir, "%s/.local/state/scionux/current/theme", home ? home : "");
	return dir;
}

int
dv_parsehex(const char *s, double rgb[3])
{
	unsigned int r, g, b;

	if (!s || s[0] != '#' || sscanf(s + 1, "%2x%2x%2x", &r, &g, &b) != 3)
		return 0;
	rgb[0] = r / 255.0;
	rgb[1] = g / 255.0;
	rgb[2] = b / 255.0;
	return 1;
}

void
dv_themedefaults(DvTheme *t)
{
	dv_parsehex("#1a1b26", t->bg);
	dv_parsehex("#e0e0e0", t->fg);
	dv_parsehex("#33ccff", t->accent);
	dv_parsehex("#f7768e", t->urgent);
	dv_parsehex("#595959", t->muted);
	dv_parsehex("#2a3350", t->selection);
	dv_parsehex("#bb9af7", t->mark);
}

int
dv_themeload(DvTheme *t)
{
	/* Each colour, by its name and then the terminal colour standing in. */
	struct {
		const char *name, *fallback;
		double *rgb;
		int rank; /* 2 named, 1 fallback, 0 not seen */
	} keys[] = {
		{ "background", "color0", t->bg, 0 },
		{ "foreground", "color7", t->fg, 0 },
		{ "accent", "color4", t->accent, 0 },
		{ "red", "color1", t->urgent, 0 },
		{ "muted", "color8", t->muted, 0 },
		{ "selection", NULL, t->selection, 0 },
		{ "icon_mark", "magenta", t->mark, 0 },
	};
	char path[PATH_MAX + 16], line[256], key[64], val[16];
	size_t i;
	FILE *f;

	snprintf(path, sizeof path, "%s/colors.toml", dv_themedir());
	if (!(f = fopen(path, "r")))
		return 0;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, " %63[A-Za-z0-9_-] = \"%15[#0-9A-Fa-f]\"", key, val) != 2)
			continue;
		for (i = 0; i < LENGTH(keys); i++) {
			if (!strcmp(key, keys[i].name)) {
				if (dv_parsehex(val, keys[i].rgb))
					keys[i].rank = 2;
			} else if (keys[i].fallback && !strcmp(key, keys[i].fallback) && keys[i].rank < 2) {
				if (dv_parsehex(val, keys[i].rgb))
					keys[i].rank = 1;
			}
		}
	}
	fclose(f);
	return 1;
}
