/* The files behind the dock's and the bar's settings (parts.h). */
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "scionux.h"
#include "parts.h"

const char *
partdir(const char *name)
{
	static char dirs[4][PATH_MAX];
	static int used;
	const char *home = getenv("HOME"), *cfg = getenv("XDG_CONFIG_HOME");
	char *dir = dirs[used++ % 4];

	if (cfg && *cfg)
		snprintf(dir, PATH_MAX, "%s/scionux/%s", cfg, name);
	else
		snprintf(dir, PATH_MAX, "%s/.config/scionux/%s", home ? home : "", name);
	for (char *p = dir + 1; *p; p++)
		if (*p == '/') {
			*p = '\0';
			mkdir(dir, 0755);
			*p = '/';
		}
	mkdir(dir, 0755);
	return dir;
}

/* A file's first word, or "". */
static void
word(const char *dir, const char *file, char *out, size_t size)
{
	char path[PATH_MAX + 64], w[32] = "";
	FILE *f;

	snprintf(path, sizeof path, "%s/%s", dir, file);
	if ((f = fopen(path, "r"))) {
		if (fscanf(f, "%31s", w) != 1)
			w[0] = '\0';
		fclose(f);
	}
	snprintf(out, size, "%s", w);
}

int
partchoice(const char *dir, const Part *p, int otherwise)
{
	char w[32];

	word(dir, p->file, w, sizeof w);
	for (int i = 0; i < p->n; i++)
		if (!strcmp(w, p->names[i]))
			return i;
	return otherwise;
}

int
partnumber(const char *dir, const char *file, int otherwise, int lo, int hi)
{
	char w[32], *end;
	long v;

	word(dir, file, w, sizeof w);
	v = strtol(w, &end, 10);
	return end == w ? otherwise : v < lo ? lo : v > hi ? hi : (int)v;
}

/* Replaced whole, so no one reads half a file. */
void
partwrite(const char *dir, const char *file, const char *text)
{
	char path[PATH_MAX + 64], tmp[PATH_MAX + 128];
	FILE *f;

	snprintf(path, sizeof path, "%s/%s", dir, file);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	if (!(f = fopen(tmp, "w")))
		return;
	fputs(text, f);
	if (fclose(f) == 0)
		rename(tmp, path);
	else
		unlink(tmp);
}

int
partsnap(const Part *p, int v)
{
	if (p->n)
		return v < 0 ? 0 : v >= p->n ? p->n - 1 : v;
	v = p->lo + (int)lround((double)(v - p->lo) / p->step) * p->step;
	return v < p->lo ? p->lo : v > p->hi ? p->hi : v;
}

void
partkeep(const char *dir, const Part *p)
{
	char text[32];

	if (p->n)
		snprintf(text, sizeof text, "%s\n", p->names[*p->value]);
	else
		snprintf(text, sizeof text, "%d\n", *p->value);
	partwrite(dir, p->file, text);
}
