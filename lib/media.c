/* What's playing, as devos-media's daemon publishes it in the root's
 * _DEVOS_MEDIA (UTF8_STRING): the active player's key on the first line, then
 * a line per player in Omarchy's order (sourcePlayers: playing first, by when
 * they started, proxies after, then by name),
 *
 *   key <TAB> flags (hex, DV_M*) <TAB> identity <TAB> desktop entry <TAB>
 *   title <TAB> artist <TAB> album <TAB> art URL
 *
 * with tabs and newlines in the fields turned into spaces. The bar, the media
 * popup and the audio panel read it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devos.h"

static char *
field(char **p)
{
	char *s = *p, *tab;

	if (!s)
		return "";
	if ((tab = strchr(s, '\t'))) {
		*tab = '\0';
		*p = tab + 1;
	} else {
		*p = NULL;
	}
	return s;
}

#define COPY(dst, src) snprintf((dst), sizeof(dst), "%s", (src))

int
dv_mediaparse(const char *text, DvMedia *m)
{
	char *copy, *line, *next, *p, *active;
	DvPlayer *pl;
	int first = 1;

	memset(m, 0, sizeof *m);
	m->active = -1;
	if (!text)
		return 0;
	copy = strdup(text);
	active = NULL;
	for (line = copy; line; line = next) {
		if ((next = strchr(line, '\n')))
			*next++ = '\0';
		if (first) {
			active = line;
			first = 0;
			continue;
		}
		if (!*line || m->n >= DV_MAXPLAYERS)
			continue;
		pl = &m->p[m->n];
		p = line;
		COPY(pl->key, field(&p));
		pl->flags = (unsigned)strtoul(field(&p), NULL, 16);
		COPY(pl->identity, field(&p));
		COPY(pl->desktop, field(&p));
		COPY(pl->title, field(&p));
		COPY(pl->artist, field(&p));
		COPY(pl->album, field(&p));
		COPY(pl->art, field(&p));
		if (*pl->key) {
			if (active && !strcmp(active, pl->key))
				m->active = m->n;
			m->n++;
		}
	}
	free(copy);
	return m->n;
}

/* The OSD's and the popup's line: "Title - Artist", MediaModel.js's
 * osdMessage (labelFor: the title, else the player's name). */
void
dv_medialine(const DvPlayer *p, char *out, size_t size, const char *fallback)
{
	const char *label = !p ? "" : *p->title ? p->title : *p->identity ? p->identity : p->desktop;

	if (!p || !*label)
		snprintf(out, size, "%s", fallback ? fallback : "");
	else if (*p->artist)
		snprintf(out, size, "%s - %s", label, p->artist);
	else
		snprintf(out, size, "%s", label);
}

int
dv_runmedia(DvMedia *m)
{
	char *buf = malloc(1 << 16);
	int r;

	if (!buf)
		return -1;
	if (dv_runread("media", buf, 1 << 16) < 0)
		*buf = '\0';
	r = dv_mediaparse(buf, m);
	free(buf);
	return r;
}
