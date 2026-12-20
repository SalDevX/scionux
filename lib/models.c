/* sxn-models' catalogs, read for the agents and Colab panels. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scionux.h"

/* A field of a line split on tabs, copied whole or cut to size. */
static void
copyfield(char *out, size_t size, const char *from)
{
	snprintf(out, size, "%s", from ? from : "");
}

int
dv_catalog(const char *path, DvModelEntry *out, int max)
{
	FILE *f = fopen(path, "r");
	char *line = NULL, *field[8], *p;
	size_t cap = 0;
	ssize_t len;
	int n = 0, nf;

	if (!f)
		return 0;
	while (n < max && (len = getline(&line, &cap, f)) >= 0) {
		if (len && line[len - 1] == '\n')
			line[--len] = '\0';
		if (!*line || *line == '#')
			continue;
		nf = 0;
		for (p = line; nf < 8;) {
			field[nf++] = p;
			if (!(p = strchr(p, '\t')))
				break;
			*p++ = '\0';
		}
		if (nf < 6)
			continue;
		memset(&out[n], 0, sizeof out[n]);
		copyfield(out[n].name, sizeof out[n].name, field[0]);
		copyfield(out[n].kind, sizeof out[n].kind, field[1]);
		copyfield(out[n].file, sizeof out[n].file, field[2]);
		out[n].gib = strtod(field[4], NULL);
		copyfield(out[n].about, sizeof out[n].about, field[5]);
		copyfield(out[n].last, sizeof out[n].last, nf >= 7 ? field[6] : NULL);
		n++;
	}
	free(line);
	fclose(f);
	return n;
}

/* Words split on dashes; a size (4b, 35b, 1.7b, and a3b's 3b) goes upper
 * case, and the first letter. */
void
dv_modeltitle(const char *name, char *out, size_t size)
{
	size_t o = 0, n, i;
	const char *w = name, *end, *p;
	int sized;

	if (!size)
		return;
	while (*w && o + 1 < size) {
		end = strchr(w, '-');
		n = end ? (size_t)(end - w) : strlen(w);
		p = w + (w[0] == 'a' && n > 1 && isdigit((unsigned char)w[1]));
		i = n - (size_t)(p - w);
		sized = i >= 2 && p[i - 1] == 'b' && isdigit((unsigned char)*p) && strspn(p, "0123456789.") == i - 1;
		if (o && o + 1 < size)
			out[o++] = ' ';
		for (i = 0; i < n && o + 1 < size; i++)
			out[o++] = sized ? (char)toupper((unsigned char)w[i]) : w[i];
		if (!end)
			break;
		w = end + 1;
	}
	out[o] = '\0';
	if (o)
		out[0] = (char)toupper((unsigned char)out[0]);
}
