/* The built-in display's backlight, for both backends: read from sysfs, set
 * with brightnessctl (which needs no root). */
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "disp.h"

static char folder[256];

int
readint(const char *path)
{
	char buf[32];
	FILE *f = fopen(path, "r");
	int n = -1;

	if (f && fgets(buf, sizeof buf, f))
		n = atoi(buf);
	if (f)
		fclose(f);
	return n;
}

/* the first backlight there is */
void
backlightfind(void)
{
	GDir *dir = g_dir_open("/sys/class/backlight", 0, NULL);
	const char *name;

	if (dir && (name = g_dir_read_name(dir)))
		snprintf(folder, sizeof folder, "/sys/class/backlight/%s", name);
	if (dir)
		g_dir_close(dir);
}

/* its level in percent, -1 without one */
int
backlight(void)
{
	char path[300];
	int cur, max;

	if (!*folder)
		return -1;
	snprintf(path, sizeof path, "%s/brightness", folder);
	cur = readint(path);
	snprintf(path, sizeof path, "%s/max_brightness", folder);
	max = readint(path);
	return cur >= 0 && max > 0 ? (int)round(cur * 100.0 / max) : -1;
}

/* the command that sets it, to free with g_strfreev */
char **
backlightcommand(int percent)
{
	char **argv = g_new0(char *, 7), *name = g_path_get_basename(folder);

	argv[0] = g_strdup("brightnessctl");
	argv[1] = g_strdup("-q");
	argv[2] = g_strdup("-d");
	argv[3] = name;
	argv[4] = g_strdup("set");
	argv[5] = g_strdup_printf("%d%%", percent);
	return argv;
}
