/* devos-agents: Omarchy's agents panel (shell/plugins/agents), dropping from
 * the bar under the button that opened it.
 *
 *   devos-agents [x]
 *
 * x is where along the bar to open (devos-bar passes DEVOS_BAR_X); without
 * either, under the pointer. Escape or a click outside closes it.
 *
 * Like Omarchy's, it is only a display: it reads the usage records that
 * devos-agent-usage (Omarchy's collectors) writes to
 * ~/.local/state/omarchy/agents/usage/, follows the folder for new ones, and
 * asks for fresh ones as it opens. A line per subscription: its mark, name
 * and plan, a meter per limit window with the time until it resets, a star
 * for the default agent and a button that starts its own. The hero's line
 * rotates through what the token counts add up to, and the starter tiles
 * hand a task to the default agent.
 *
 * Left out for now: adding and signing in to subscriptions, several accounts
 * on one agent, balances and spend, local models, dragging lines into order,
 * and syncing between machines. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo-xlib.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "devos.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

#define GL_AGENTS  "\U000f16a3"
#define GL_LAUNCH  "\U000f07b7"
#define GL_STAR    "\U000f04ce"
#define GL_NOSTAR  "\U000f04d2"
#define GL_NOTE    "\U000f02fd"

#define MAXLINES   16
#define MAXWINDOWS 8
#define MAXSCOPED  4
#define LABELRATIO 0.34 /* labelColumnRatio: a limit's title, of the line */
#define METERH     4    /* Meter's thickness at the default control height */

/* ------------------------------------------------------------------ data */

typedef struct {
	char title[48];
	double percent;
	gint64 reset;              /* ms since the epoch; 0 for none */
	struct { char title[48]; double percent; } scoped[MAXSCOPED];
	int nscoped;
} Limit;

typedef struct {
	char id[32], name[64], plan[64], account[128], note[512];
	char harness[32];          /* the coding agent it opens, if installed */
	Limit limits[MAXWINDOWS];
	int nlimits, stale;
	gint64 fetched;
	cairo_surface_t *mark;
} Line;

static Line lines[MAXLINES];
static int nlines;
static char phrases[6][96];
static int nphrases, phrase;
static char defaultagent[32];

/* ------------------------------------------------------------------- view */

enum { H_MARK, H_STAR, H_LAUNCH, H_STARTER, H_LIMIT, H_NOTE, H_PLAN };

typedef struct {
	DvRect r;
	int kind, index;
	char tip[512];
} Hit;

static Hit hits[128];
static int nhits;

/* the keyboard cursor: a kind and index (H_MARK, H_STAR, H_LAUNCH with a
 * line, H_STARTER with a tile), shown once a key or the pointer moves it */
static int curkind = -1, curindex = -1, cursoron;
static int engagedline = -1;         /* the line the pointer is over */

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winh, anchor;
static double ox, oy, cw;
static double px = -1, py = -1;
static int tiphit = -1;
static guint tipid, redrawid, fadeid;
static struct timespec fadefrom;
static double metaalpha = 1;
static char usagedir[1024], exedir[1024];

static void redraw(void);
static void findharness(Line *l);

/* -------------------------------------------------------------- reading */

static const char *
str(JsonObject *o, const char *key)
{
	JsonNode *n = o ? json_object_get_member(o, key) : NULL;

	return n && JSON_NODE_HOLDS_VALUE(n) && json_node_get_value_type(n) == G_TYPE_STRING
	       ? json_node_get_string(n) : "";
}

static double
num(JsonObject *o, const char *key)
{
	JsonNode *n = o ? json_object_get_member(o, key) : NULL;

	if (!n || !JSON_NODE_HOLDS_VALUE(n))
		return 0;
	switch (json_node_get_value_type(n)) {
	case G_TYPE_INT64:
		return json_node_get_int(n);
	case G_TYPE_DOUBLE:
		return json_node_get_double(n);
	case G_TYPE_BOOLEAN:
		return json_node_get_boolean(n);
	default:
		return 0;
	}
}

static JsonArray *
arr(JsonObject *o, const char *key)
{
	JsonNode *n = o ? json_object_get_member(o, key) : NULL;

	return n && JSON_NODE_HOLDS_ARRAY(n) ? json_node_get_array(n) : NULL;
}

static JsonObject *
obj(JsonObject *o, const char *key)
{
	JsonNode *n = o ? json_object_get_member(o, key) : NULL;

	return n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
}

static gint64
nowms(void)
{
	return g_get_real_time() / 1000;
}

static gint64
parsetime(const char *iso)
{
	GDateTime *t = *iso ? g_date_time_new_from_iso8601(iso, NULL) : NULL;
	gint64 ms;

	if (!t)
		return 0;
	ms = g_date_time_to_unix(t) * 1000 + g_date_time_get_microsecond(t) / 1000;
	g_date_time_unref(t);
	return ms;
}

/* windowTitle: Claude spells its windows out ("Session (5-hour)"), Codex
 * abbreviates them ("5h window"); both land on Session, Weekly or Monthly. */
static void
windowtitle(const char *label, char *out, size_t size)
{
	char *low = g_ascii_strdown(label, -1), *paren;
	int islong = strstr(low, "week") || strstr(low, "7-day") || strstr(low, "seven") || strstr(low, "month") ||
	             strstr(low, "30-day");

	if (strstr(low, "month"))
		snprintf(out, size, "Monthly");
	else if (islong)
		snprintf(out, size, "Weekly");
	else if (strstr(low, "session") || g_regex_match_simple("\\d+\\s*-?\\s*(h|m)", low, 0, 0))
		snprintf(out, size, "Session");
	else {
		snprintf(out, size, "%s", label);
		if ((paren = strchr(out, '(')))
			*paren = '\0';
		g_strstrip(out);
		if (!*out)
			snprintf(out, size, "Limit");
	}
	g_free(low);
}

/* displayWindows: a model-scoped window ("Fable Weekly") rides the window
 * it's named for as a tick on its meter. */
static void
readlimits(Line *l, JsonObject *rec)
{
	JsonArray *a = arr(rec, "limits");
	Limit all[MAXWINDOWS];
	int n = 0, i, j, base;
	gint64 now = nowms();
	char *sp;

	for (i = 0; a && i < (int)json_array_get_length(a) && n < MAXWINDOWS; i++) {
		JsonObject *e = json_array_get_object_element(a, i);
		double pct = num(e, "percent");

		if (!e || pct < 0 || !json_object_has_member(e, "percent"))
			continue;
		memset(&all[n], 0, sizeof all[n]);
		if (*str(e, "title"))
			snprintf(all[n].title, sizeof all[n].title, "%s", str(e, "title"));
		else
			windowtitle(str(e, "label"), all[n].title, sizeof all[n].title);
		all[n].reset = parsetime(str(e, "resetsAt"));
		all[n].percent = all[n].reset && all[n].reset <= now ? 0 : pct;
		if (all[n].reset && all[n].reset <= now)
			all[n].reset = 0;
		n++;
	}
	l->nlimits = 0;
	for (i = 0; i < n; i++)
		if (!g_regex_match_simple("^.+ (Session|Weekly|Monthly)$", all[i].title, 0, 0))
			l->limits[l->nlimits++] = all[i];
	for (i = 0; i < n; i++) {
		if (!g_regex_match_simple("^.+ (Session|Weekly|Monthly)$", all[i].title, 0, 0))
			continue;
		sp = strrchr(all[i].title, ' ');
		for (base = -1, j = 0; j < l->nlimits; j++)
			if (!strcmp(l->limits[j].title, sp + 1))
				base = j;
		if (base >= 0 && l->limits[base].nscoped < MAXSCOPED) {
			Limit *b = &l->limits[base];

			snprintf(b->scoped[b->nscoped].title, sizeof b->scoped[0].title, "%.*s",
			         (int)(sp - all[i].title), all[i].title);
			b->scoped[b->nscoped++].percent = all[i].percent;
		} else if (base < 0 && l->nlimits < MAXWINDOWS) {
			l->limits[l->nlimits++] = all[i];
		}
	}
}

/* Main.qml's friendlyModelName: claude-opus-4-8 is Opus 4.8. */
static void
modelname(const char *id, char *out, size_t size)
{
	char **parts, *name = g_strdup(id), **p;
	GString *g = g_string_new(""), *version = g_string_new("");
	size_t n;

	if (g_str_has_prefix(name, "claude-"))
		memmove(name, name + 7, strlen(name + 7) + 1);
	n = strlen(name);
	if (n > 9 && name[n - 9] == '-' && strspn(name + n - 8, "0123456789") == 8)
		name[n - 9] = '\0';
	parts = g_strsplit(name, "-", -1);
	for (p = parts; *p; p++) {
		if (!**p)
			continue;
		if (g_ascii_isdigit(**p)) {
			g_string_append_printf(version, "%s%s", version->len ? "." : "", *p);
			continue;
		}
		if (version->len) {
			g_string_append_printf(g, "%s%s", g->len ? " " : "", version->str);
			g_string_truncate(version, 0);
		}
		if (g->len)
			g_string_append_c(g, ' ');
		if (!strcmp(*p, "gpt"))
			g_string_append(g, "GPT");
		else if (!strcmp(*p, "deepseek"))
			g_string_append(g, "DeepSeek");
		else
			g_string_append_printf(g, "%c%s", g_ascii_toupper(**p), *p + 1);
	}
	if (version->len)
		g_string_append_printf(g, "%s%s", g->len ? " " : "", version->str);
	snprintf(out, size, "%s", g->len ? g->str : "Unknown model");
	g_strfreev(parts);
	g_string_free(g, TRUE);
	g_string_free(version, TRUE);
	g_free(name);
}

/* formatTokenCount: 185.3M */
static void
tokens(double n, char *out, size_t size)
{
	if (n >= 1e9)
		snprintf(out, size, "%.1fB", n / 1e9);
	else if (n >= 1e6)
		snprintf(out, size, "%.1fM", n / 1e6);
	else if (n >= 1e3)
		snprintf(out, size, "%.1fK", n / 1e3);
	else
		snprintf(out, size, "%.0f", n);
}

/* I18n.formatNumber for a count: 1,234 */
static void
count(double n, char *out, size_t size)
{
	char digits[32];
	int len, i, o = 0;

	snprintf(digits, sizeof digits, "%.0f", n);
	len = strlen(digits);
	for (i = 0; i < len && o < (int)size - 2; i++) {
		if (i > 0 && (len - i) % 3 == 0)
			out[o++] = ',';
		out[o++] = digits[i];
	}
	out[o] = '\0';
}

static cairo_surface_t *
loadmark(const char *id)
{
	char path[2048];
	double lum = 0.2126 * theme.bg[0] + 0.7152 * theme.bg[1] + 0.0722 * theme.bg[2];
	cairo_surface_t *s = NULL;

	/* a twin drawn dark, for a light background, where there is one */
	if (lum > 0.5) {
		snprintf(path, sizeof path, "%s/marks/%s-light.svg", exedir, id);
		s = dv_iconfile(path, DV_HEADING, 0);
	}
	if (!s) {
		snprintf(path, sizeof path, "%s/marks/%s.svg", exedir, id);
		s = dv_iconfile(path, DV_HEADING, 0);
	}
	return s;
}

static int
lineorder(const void *a, const void *b)
{
	const Line *x = a, *y = b;
	int i, ix = LENGTH(harnesses), iy = LENGTH(harnesses);

	for (i = 0; i < (int)LENGTH(harnesses); i++) {
		if (!strcmp(harnesses[i][0], x->id))
			ix = i;
		if (!strcmp(harnesses[i][0], y->id))
			iy = i;
	}
	return ix != iy ? ix - iy : strcmp(x->id, y->id);
}

/* Reads every record: a line for each with a subscription (limits or a
 * plan), and the hero's phrases from all of them (summaryPhrases). */
static void
readrecords(void)
{
	GDir *dir = g_dir_open(usagedir, 0, NULL);
	const char *f;
	double week = 0, today = 0, prompts = 0, sessions = 0, best;
	GHashTable *byday = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	GHashTable *bymodel = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	GHashTableIter it;
	gpointer k, v;
	char top[96] = "", busiest[16] = "", a[32], b[32];
	int i;

	for (i = 0; i < nlines; i++)
		if (lines[i].mark)
			cairo_surface_destroy(lines[i].mark);
	nlines = 0;
	while (dir && (f = g_dir_read_name(dir))) {
		char *path;
		JsonParser *p;
		JsonObject *rec, *models;
		JsonArray *days;
		GList *ids, *m;
		int hasdata, hassub;

		if (*f == '.' || !g_str_has_suffix(f, ".json"))
			continue;
		path = g_build_filename(usagedir, f, NULL);
		p = json_parser_new();
		if (!json_parser_load_from_file(p, path, NULL) || !JSON_NODE_HOLDS_OBJECT(json_parser_get_root(p))) {
			g_object_unref(p);
			g_free(path);
			continue;
		}
		g_free(path);
		rec = json_node_get_object(json_parser_get_root(p));

		/* providerHasData, providerHasSubscription */
		hasdata = num(rec, "totalPrompts") > 0 || num(rec, "totalSessions") > 0 || num(rec, "activeDays") > 0 ||
		          num(rec, "todayPrompts") > 0 || num(rec, "todaySessions") > 0 ||
		          (arr(rec, "limits") && json_array_get_length(arr(rec, "limits"))) ||
		          (num(rec, "ready") && *str(rec, "tierLabel"));
		hassub = (arr(rec, "limits") && json_array_get_length(arr(rec, "limits"))) || *str(rec, "tierLabel");
		if (!hasdata) {
			g_object_unref(p);
			continue;
		}

		days = arr(rec, "recentDays");
		for (i = 0; days && i < (int)json_array_get_length(days); i++) {
			JsonObject *d = json_array_get_object_element(days, i);
			double t = num(d, "messageCount"), *sum;

			week += t;
			if (!(sum = g_hash_table_lookup(byday, str(d, "date")))) {
				sum = g_new0(double, 1);
				g_hash_table_insert(byday, g_strdup(str(d, "date")), sum);
			}
			*sum += t;
		}
		today += num(rec, "todayTotalTokens");
		if (!json_object_has_member(rec, "hasPromptStats") || num(rec, "hasPromptStats")) {
			prompts += num(rec, "todayPrompts");
			sessions += num(rec, "todaySessions");
		}
		if ((models = obj(rec, "modelUsage"))) {
			ids = json_object_get_members(models);
			for (m = ids; m; m = m->next) {
				JsonObject *u = obj(models, m->data);
				char name[96];
				double *sum;

				modelname(m->data, name, sizeof name);
				if (!(sum = g_hash_table_lookup(bymodel, name))) {
					sum = g_new0(double, 1);
					g_hash_table_insert(bymodel, g_strdup(name), sum);
				}
				*sum += num(u, "inputTokens") + num(u, "outputTokens") + num(u, "cacheReadInputTokens") +
				        num(u, "cacheCreationInputTokens");
			}
			g_list_free(ids);
		}

		if (hassub && nlines < MAXLINES) {
			Line *l = &lines[nlines++];
			const char *tier = str(rec, "tierLabel");

			memset(l, 0, sizeof *l);
			snprintf(l->id, sizeof l->id, "%s", str(rec, "id"));
			snprintf(l->name, sizeof l->name, "%s", *str(rec, "name") ? str(rec, "name") : str(rec, "id"));
			snprintf(l->plan, sizeof l->plan, "%s", tier);
			l->plan[0] = g_ascii_toupper(l->plan[0]);
			snprintf(l->account, sizeof l->account, "%s", str(rec, "accountName"));
			l->stale = num(rec, "limitsStale") != 0;
			l->fetched = (gint64)num(rec, "limitsFetchedAt");
			/* usageNote: what keeps the numbers from being current */
			if (*str(rec, "usageStatusText") || (l->stale && *str(rec, "authHelpText")))
				snprintf(l->note, sizeof l->note, "%s", *str(rec, "authHelpText") ? str(rec, "authHelpText")
				                                                                  : str(rec, "usageStatusText"));
			readlimits(l, rec);
			findharness(l);
			l->mark = loadmark(l->id);
		}
		g_object_unref(p);
	}
	if (dir)
		g_dir_close(dir);
	qsort(lines, nlines, sizeof *lines, lineorder);

	nphrases = 0;
	if (week > 0) {
		tokens(week, a, sizeof a);
		snprintf(phrases[nphrases++], sizeof phrases[0], "%s %s this week", a, week == 1 ? "token" : "tokens");
	}
	if (today > 0) {
		tokens(today, a, sizeof a);
		snprintf(phrases[nphrases++], sizeof phrases[0], "%s %s today", a, today == 1 ? "token" : "tokens");
	}
	best = 0;
	g_hash_table_iter_init(&it, bymodel);
	while (g_hash_table_iter_next(&it, &k, &v))
		if (!*top || *(double *)v > best)
			snprintf(top, sizeof top, "%s", (char *)k), best = *(double *)v;
	if (*top && best > 0)
		snprintf(phrases[nphrases++], sizeof phrases[0], "Mostly %s", top);
	best = 0;
	g_hash_table_iter_init(&it, byday);
	while (g_hash_table_iter_next(&it, &k, &v))
		if (!*busiest || *(double *)v > best)
			snprintf(busiest, sizeof busiest, "%s", (char *)k), best = *(double *)v;
	if (*busiest && best > 0) {
		struct tm tm = { 0 };

		if (strptime(busiest, "%Y-%m-%d", &tm)) {
			mktime(&tm);
			strftime(b, sizeof b, "%A", &tm);
			snprintf(phrases[nphrases++], sizeof phrases[0], "Busiest day: %s", b);
		}
	}
	if (prompts > 0) {
		count(prompts, a, sizeof a);
		snprintf(phrases[nphrases++], sizeof phrases[0], "%s %s today", a, prompts == 1 ? "prompt" : "prompts");
	}
	if (sessions > 0) {
		count(sessions, a, sizeof a);
		snprintf(phrases[nphrases++], sizeof phrases[0], "%s %s today", a, sessions == 1 ? "session" : "sessions");
	}
	g_hash_table_destroy(byday);
	g_hash_table_destroy(bymodel);
}

/* devos-agent's default, as long as it's installed */
static void
readdefault(void)
{
	char *path = g_build_filename(g_get_user_config_dir(), "devos", "agent", NULL), *text = NULL, *prog;

	*defaultagent = '\0';
	if (g_file_get_contents(path, &text, NULL, NULL)) {
		g_strstrip(text);
		if ((prog = g_find_program_in_path(text))) {
			snprintf(defaultagent, sizeof defaultagent, "%s", text);
			g_free(prog);
		}
		g_free(text);
	}
	g_free(path);
}

/* The coding agent a line opens, when it's installed; NULL otherwise. */
static const char *
harness(const Line *l)
{
	return *l->harness ? l->harness : NULL;
}

static void
findharness(Line *l)
{
	char *prog;
	int i;

	*l->harness = '\0';
	for (i = 0; i < (int)LENGTH(harnesses); i++)
		if (!strcmp(harnesses[i][0], l->id) && (prog = g_find_program_in_path(harnesses[i][1]))) {
			g_free(prog);
			snprintf(l->harness, sizeof l->harness, "%s", harnesses[i][1]);
		}
}

static int
isdefault(const Line *l)
{
	const char *h = harness(l);

	return h && !strcmp(h, defaultagent);
}

/* ------------------------------------------------------------- measuring */

static cairo_t *
context(cairo_surface_t *s)
{
	cairo_t *cr = cairo_create(s);
	cairo_font_options_t *fo = cairo_font_options_create();

	/* as the network panel: Qt's fractional advances */
	cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
	cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_SLIGHT);
	cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
	cairo_set_font_options(cr, fo);
	cairo_font_options_destroy(fo);
	return cr;
}

static void
addhit(DvRect r, int kind, int index, const char *tip)
{
	if (nhits < (int)LENGTH(hits)) {
		hits[nhits] = (Hit){ r, kind, index, "" };
		if (tip)
			snprintf(hits[nhits].tip, sizeof hits[nhits].tip, "%s", tip);
		nhits++;
	}
}

static int
lit(int kind, int index)
{
	return cursoron && curkind == kind && curindex == index;
}

static int
starters_shown(void)
{
	return *defaultagent != '\0';
}

/* formatDuration: 4d 3h, 2h 15m, 40m */
static void
duration(gint64 ms, char *out, size_t size)
{
	gint64 minutes = ms / 60000, hours = minutes / 60, days = hours / 24;

	if (ms <= 0)
		snprintf(out, size, "now");
	else if (days > 0)
		snprintf(out, size, "%" G_GINT64_FORMAT "d %" G_GINT64_FORMAT "h", days, hours % 24);
	else if (hours > 0)
		snprintf(out, size, "%" G_GINT64_FORMAT "h %" G_GINT64_FORMAT "m", hours, minutes % 60);
	else
		snprintf(out, size, "%" G_GINT64_FORMAT "m", minutes > 1 ? minutes : 1);
}

/* ---------------------------------------------------------------- layout */

static double
textbaseline(cairo_t *cr, int px, int weight)
{
	PangoLayout *l = dv_text(cr, font, "Ag", px, weight);
	double b = pango_layout_get_baseline(l) / (double)PANGO_SCALE;

	g_object_unref(l);
	return b;
}

/* CompactLimit: title, meter, time left; the exact share in its tooltip. */
static double
limitrow(cairo_t *cr, Line *l, int li, int wi, double y, int draw)
{
	Limit *w = &l->limits[wi];
	double h = dv_textheight(cr, font, DV_BODYSMALL), titlew = cw * LABELRATIO;
	double valuew = ceil(dv_textwidth(cr, font, "00h 00m", DV_BODYSMALL, PANGO_WEIGHT_NORMAL));
	double mx = ox + titlew, mw = ox + cw - valuew - 20 - mx, tickw = 2, tickh = METERH * 2.5;
	gint64 left = w->reset ? w->reset - nowms() : -1;
	char tip[512], d[32], age[64] = "";
	int i, alarming = w->percent >= 0.9;
	GString *g;

	if (!draw)
		return h;
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, w->title, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox, y, titlew, DV_LEFT);
	dv_meter(cr, &theme, mx, round(y + (h - METERH) / 2), mw, METERH, w->percent, alarming);
	for (i = 0; i < w->nscoped; i++) {
		double along = fmin(fmax(mw * fmin(fmax(w->scoped[i].percent, 0), 1) - tickw / 2, 0), mw - tickw);

		dv_roundrect(cr, mx + along, y + (h - tickh) / 2, tickw, tickh, tickw / 2);
		dv_rgba(cr, alarming ? theme.urgent : theme.fg, 1);
		cairo_fill(cr);
	}
	if (left > 0) {
		duration(left, d, sizeof d);
		dv_darker(cr, theme.fg, 1.55, 1);
		dv_label(cr, font, d, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox + cw, y, 0, DV_RIGHT);
	} else if (wi == 0 && *l->note) {
		DvRect r = { ox + cw - dv_textwidth(cr, font, GL_NOTE, DV_CAPTION, PANGO_WEIGHT_NORMAL), y, 0,
		             dv_textheight(cr, font, DV_CAPTION) };

		r.w = ox + cw - r.x;
		dv_darker(cr, theme.fg, 1.55, 1);
		dv_label(cr, font, GL_NOTE, DV_CAPTION, PANGO_WEIGHT_NORMAL, r.x, y + (h - r.h) / 2, 0, DV_LEFT);
		addhit(r, H_NOTE, li, l->note);
	}

	/* the tooltip: used and reset, how old kept numbers are, the scoped */
	g = g_string_new("");
	if (left > 0) {
		duration(left, d, sizeof d);
		g_string_append_printf(g, "%s: %.0f%% used · resets in %s", w->title, round(w->percent * 100), d);
	} else {
		g_string_append_printf(g, "%s: %.0f%% used", w->title, round(w->percent * 100));
	}
	if (l->stale) {
		gint64 since = nowms() - l->fetched;

		if (l->fetched > 0 && since > 60000) {
			duration(since, d, sizeof d);
			snprintf(age, sizeof age, "Last updated %s ago", d);
		} else {
			snprintf(age, sizeof age, l->fetched > 0 ? "Last updated less than a minute ago"
			                                         : "Last updated time unavailable");
		}
		g_string_append_printf(g, "\n%s", age);
	}
	for (i = 0; i < w->nscoped; i++)
		g_string_append_printf(g, "\n%s %s: %.0f%% used", w->scoped[i].title, w->title,
		                       round(w->scoped[i].percent * 100));
	snprintf(tip, sizeof tip, "%s", g->str);
	g_string_free(g, TRUE);
	addhit((DvRect){ ox, y, cw, h }, H_LIMIT, li * MAXWINDOWS + wi, tip);
	return h;
}

/* ProviderSection: a separator, then the head (mark, name, plan, note,
 * buttons), then a row per limit window. */
static double
section(cairo_t *cr, int li, double y0, int draw)
{
	Line *l = &lines[li];
	double y = y0, nameh = dv_textheight(cr, font, DV_BODY), headh = fmax(DV_HEADING, nameh);
	double ab = dv_iconbuttonsize(DV_TITLE), bx = ox + cw, namex = ox + DV_HEADING + 10, textend, x, w;
	const char *h = harness(l);
	int engaged = engagedline == li || (cursoron && curindex == li && curkind != H_STARTER), i, def = isdefault(l);
	DvRect r;

	if (draw)
		dv_separator(cr, &theme, ox, y, cw);
	y += 1 + 16;

	if (draw) {
		/* the buttons, from the right: the terminal, then the star, which
		 * keeps its place while hidden so the terminal doesn't move */
		if (h) {
			bx -= ab;
			r = (DvRect){ bx, round(y + (headh - ab) / 2), ab, ab };
			dv_iconbutton(cr, &theme, font, r, GL_LAUNCH, DV_TITLE,
			              DV_OUTLINED | (lit(H_LAUNCH, li) || (engagedline == li && dv_in(r, px, py)) ? DV_HOT : 0));
			{
				char tip[96];

				snprintf(tip, sizeof tip, "Start %s", l->name);
				addhit(r, H_LAUNCH, li, tip);
			}
			bx -= 6;
			bx -= ab;
			r = (DvRect){ bx, round(y + (headh - ab) / 2), ab, ab };
			if (def || engaged) {
				char tip[96];
				int hot = lit(H_STAR, li) || (engagedline == li && dv_in(r, px, py));

				/* the default's star shows at rest; hovered, it says so */
				if (def && !hot)
					dv_rgba(cr, theme.accent, 1);
				if (def) {
					if (hot)
						dv_box(cr, r, DV_RADIUS, theme.accent, 0, DV_LINEHOT);
					dv_rgba(cr, theme.accent, 1);
					dv_label(cr, font, GL_STAR, DV_TITLE, PANGO_WEIGHT_NORMAL, round(r.x + r.w / 2),
					         round(r.y + (r.h - dv_textheight(cr, font, DV_TITLE)) / 2), 0, DV_CENTER);
				} else {
					dv_iconbutton(cr, &theme, font, r, GL_NOSTAR, DV_TITLE, DV_OUTLINED | (hot ? DV_HOT : 0));
				}
				snprintf(tip, sizeof tip, def ? "Default agent" : "Make %s the default agent", l->name);
				addhit(r, H_STAR, li, tip);
			}
		}
		textend = bx - 8;

		/* the mark, lit by the keyboard as Omarchy's drag handle is */
		r = (DvRect){ ox, y + (headh - DV_HEADING) / 2, DV_HEADING, DV_HEADING };
		if (lit(H_MARK, li))
			dv_surface(cr, (DvRect){ r.x - 5, r.y - 5, r.w + 10, r.h + 10 }, theme.fg, DV_HOT);
		if (l->mark) {
			cairo_set_source_surface(cr, l->mark, r.x, r.y);
			cairo_paint(cr);
		} else {
			dv_rgba(cr, theme.fg, 1);
			dv_label(cr, font, GL_AGENTS, DV_HEADING, PANGO_WEIGHT_NORMAL, r.x, r.y, 0, DV_LEFT);
		}
		addhit(r, H_MARK, li, NULL);

		/* the name, then the plan on its baseline, then a note */
		dv_rgba(cr, theme.fg, 1);
		x = namex + dv_label(cr, font, l->name, DV_BODY, PANGO_WEIGHT_BOLD, namex, y + (headh - nameh) / 2,
		                     fmax(0, textend - namex), DV_LEFT);
		if (*l->plan && x + 8 < textend) {
			double by = y + (headh - nameh) / 2 + textbaseline(cr, DV_BODY, PANGO_WEIGHT_BOLD) -
			            textbaseline(cr, DV_CAPTION, PANGO_WEIGHT_NORMAL);

			x += 8;
			dv_darker(cr, theme.fg, 1.55, 1);
			w = dv_label(cr, font, l->plan, DV_CAPTION, PANGO_WEIGHT_NORMAL, x, by, textend - x, DV_LEFT);
			if (*l->account)
				addhit((DvRect){ x, by, w, dv_textheight(cr, font, DV_CAPTION) }, H_PLAN, li, l->account);
			x += w;
		}
		if (*l->note && !(l->nlimits > 0 && l->limits[0].reset == 0) && x + 8 < textend) {
			double nh = dv_textheight(cr, font, DV_CAPTION);

			x += 8;
			dv_darker(cr, theme.fg, 1.55, 1);
			w = dv_label(cr, font, GL_NOTE, DV_CAPTION, PANGO_WEIGHT_NORMAL, x, y + (headh - nh) / 2, 0, DV_LEFT);
			addhit((DvRect){ x, y + (headh - nh) / 2, w, nh }, H_NOTE, li, l->note);
		}
	}
	y += headh;
	if (l->nlimits > 0) {
		y += 16;
		for (i = 0; i < l->nlimits; i++) {
			if (i > 0)
				y += 12;
			y += limitrow(cr, l, li, i, y, draw);
		}
	}
	return y - y0;
}

/* StarterTile: the glyph in the accent and what it makes, on a soft tile
 * that warms to the accent when it has the cursor or the pointer. */
static double
startersection(cairo_t *cr, double y0, int draw)
{
	double y = y0, gh = dv_textheight(cr, font, DV_HEADING), th = dv_textheight(cr, font, DV_BODY);
	double tileh = fmax(gh, th) + 20, tilew = (cw - 10) / 2, gw, tw, x;
	int i;

	if (draw)
		dv_separator(cr, &theme, ox, y, cw);
	y += 1 + 16;
	y += dv_header(cr, &theme, font, draw ? "MAKE SOMETHING COOL" : NULL, ox, y);
	y += 12;
	for (i = 0; i < (int)LENGTH(starters); i++) {
		DvRect r = { ox + (i % 2) * (tilew + 10), y + (i / 2) * (tileh + 10), tilew, tileh };
		int hot = lit(H_STARTER, i) || dv_in(r, px, py);
		char tip[96];

		if (!draw)
			continue;
		dv_box(cr, r, DV_RADIUS, hot ? theme.accent : theme.fg, hot ? 0.14 : 0.05, 0);
		gw = dv_textwidth(cr, font, starters[i].glyph, DV_HEADING, PANGO_WEIGHT_NORMAL);
		tw = dv_textwidth(cr, font, starters[i].label, DV_BODY, PANGO_WEIGHT_BOLD);
		x = round(r.x + (r.w - gw - 8 - tw) / 2);
		dv_rgba(cr, theme.accent, 1);
		dv_label(cr, font, starters[i].glyph, DV_HEADING, PANGO_WEIGHT_NORMAL, x, round(r.y + (r.h - gh) / 2), 0,
		         DV_LEFT);
		dv_rgba(cr, hot ? theme.accent : theme.fg, 1);
		dv_label(cr, font, starters[i].label, DV_BODY, PANGO_WEIGHT_BOLD, x + gw + 8, round(r.y + (r.h - th) / 2),
		         0, DV_LEFT);
		snprintf(tip, sizeof tip, "Start your default agent on a new %s", starters[i].label);
		for (char *c = tip; *c; c++)
			*c = c > tip + 34 ? g_ascii_tolower(*c) : *c;
		addhit(r, H_STARTER, i, tip);
	}
	y += ((LENGTH(starters) + 1) / 2) * (tileh + 10) - 10;
	return y - y0;
}

static double
layout(cairo_t *cr, int draw)
{
	double y = oy;
	const char *meta = nphrases ? phrases[phrase % nphrases] : "Let's make something cool";
	int i;

	nhits = 0;
	y += dv_hero(cr, &theme, font, ox, y, cw, GL_AGENTS, theme.fg, 1, "Agents", meta, NULL, metaalpha, 0, 0, draw);
	for (i = 0; i < nlines; i++)
		y += 16 + section(cr, i, y + 16, draw);
	if (starters_shown())
		y += 16 + startersection(cr, y + 16, draw);
	return y - oy;
}

/* --------------------------------------------------------------- drawing */

static void
tooltip(cairo_t *cr)
{
	Hit *h;
	double y;

	if (tiphit < 0 || tiphit >= nhits || !*hits[tiphit].tip || !dv_in(hits[tiphit].r, px, py))
		return;
	h = &hits[tiphit];
	y = h->r.y + h->r.h + 4;
	if (y + 28 > winh - 4)
		y = h->r.y - 4 - (dv_textheight(cr, font, DV_BODYSMALL) + 2 * DV_PADY + 2);
	dv_tooltip(cr, &theme, font, h->tip, h->r.x + h->r.w / 2, y, 4, width - 4);
}

static void
resize(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	int h = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	int maxh = fmin(maxheight + 2 * (DV_POPUPPAD + DV_POPUPBORDER), DisplayHeight(dpy, screen) - winy - edge);

	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	if (h > maxh)
		h = maxh;
	if (h != winh) {
		winh = h;
		XResizeWindow(dpy, win, width, winh);
		cairo_xlib_surface_set_size(surface, width, winh);
	}
}

static void
draw(void)
{
	cairo_t *cr;

	/* a fading phrase doesn't change the card's height */
	if (!fadeid)
		resize();
	cr = context(surface);
	cairo_push_group(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	dv_roundrect(cr, 0, 0, width, winh, DV_RADIUS);
	dv_rgba(cr, theme.bg, 1);
	cairo_fill(cr);
	dv_roundrect(cr, 1, 1, width - 2, winh - 2, DV_RADIUS - 1);
	dv_rgba(cr, theme.accent, 1);
	cairo_set_line_width(cr, DV_POPUPBORDER);
	cairo_stroke(cr);

	cairo_save(cr);
	dv_roundrect(cr, DV_POPUPBORDER, DV_POPUPBORDER, width - 2 * DV_POPUPBORDER, winh - 2 * DV_POPUPBORDER,
	             DV_RADIUS - DV_POPUPBORDER);
	cairo_clip(cr);
	layout(cr, 1);
	tooltip(cr);
	cairo_restore(cr);

	cairo_pop_group_to_source(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	XFlush(dpy);
}

static gboolean
redrawnow(gpointer data)
{
	redrawid = 0;
	draw();
	return G_SOURCE_REMOVE;
}

static void
redraw(void)
{
	if (!redrawid)
		redrawid = g_idle_add(redrawnow, NULL);
}

/* --------------------------------------------------------------- actions */

static void
quit(void)
{
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	XFlush(dpy);
	exit(0);
}

static void
spawn(char **argv)
{
	GError *err = NULL;

	if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL, &err)) {
		fprintf(stderr, "devos-agents: %s\n", err->message);
		g_error_free(err);
	}
}

static GPid refreshing;

static void
refreshed(GPid pid, gint status, gpointer data)
{
	g_spawn_close_pid(pid);
	refreshing = 0;
}

/* Asks the collectors for fresh records; the folder's monitor redraws as
 * each lands. One at a time. */
static void
refresh(int force)
{
	char *path = g_build_filename(exedir, "devos-agent-usage", NULL);
	char *argv[] = { path, force ? "--force" : NULL, NULL };

	if (!refreshing && g_spawn_async(NULL, argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL,
	                                 NULL, NULL, &refreshing, NULL))
		g_child_watch_add(refreshing, refreshed, NULL);
	g_free(path);
}

static void
launch(int li)
{
	const char *h = harness(&lines[li]);
	char *argv[] = { "devos-agent", "open", (char *)h, NULL };

	if (!h)
		return;
	spawn(argv);
	quit();
}

/* The star: this line's agent becomes the default, without opening it. */
static void
makedefault(int li)
{
	const char *h = harness(&lines[li]);
	char *argv[] = { "devos-agent", "default", (char *)h, NULL };

	if (!h || isdefault(&lines[li]))
		return;
	spawn(argv);
	snprintf(defaultagent, sizeof defaultagent, "%s", h);
	redraw();
}

static void
startprompt(int i)
{
	char *argv[] = { "devos-agent", "prompt", (char *)starters[i].prompt, NULL };

	spawn(argv);
	quit();
}

static void
activate(int kind, int index)
{
	switch (kind) {
	case H_LAUNCH:
	case H_MARK:
		launch(index);
		break;
	case H_STAR:
		makedefault(index);
		break;
	case H_STARTER:
		startprompt(index);
		break;
	}
}

/* ------------------------------------------------------------- keyboard */

/* The rows the keys walk (Panel.qml's keyRows): each line's mark, star and
 * terminal, then the starters two by two. */
typedef struct { int kind[3], index[3], n; } Row;

static int
rows(Row *out, int max)
{
	int n = 0, i;

	for (i = 0; i < nlines && n < max; i++) {
		Row *r = &out[n++];

		r->n = 0;
		r->kind[r->n] = H_MARK, r->index[r->n++] = i;
		if (harness(&lines[i])) {
			r->kind[r->n] = H_STAR, r->index[r->n++] = i;
			r->kind[r->n] = H_LAUNCH, r->index[r->n++] = i;
		}
	}
	if (starters_shown())
		for (i = 0; i < (int)LENGTH(starters) && n < max; i += 2) {
			Row *r = &out[n++];

			r->n = 0;
			r->kind[r->n] = H_STARTER, r->index[r->n++] = i;
			if (i + 1 < (int)LENGTH(starters))
				r->kind[r->n] = H_STARTER, r->index[r->n++] = i + 1;
		}
	return n;
}

static void
move(int dx, int dy)
{
	Row rs[MAXLINES + 8];
	int n = rows(rs, LENGTH(rs)), r = -1, c = 0, i, j;

	if (!n)
		return;
	for (i = 0; i < n; i++)
		for (j = 0; j < rs[i].n; j++)
			if (rs[i].kind[j] == curkind && rs[i].index[j] == curindex)
				r = i, c = j;
	/* the first key only shows where the cursor is */
	if (!cursoron || r < 0) {
		cursoron = 1;
		if (r < 0)
			r = 0, c = rs[0].n - 1;
	} else if (dy) {
		int wasstarter = rs[r].kind[0] == H_STARTER;

		r = (r + dy + n) % n;
		/* Up and Down land on a line's terminal, the starters in their column */
		c = rs[r].kind[0] == H_STARTER && wasstarter ? fmin(c, rs[r].n - 1) : rs[r].n - 1;
	} else if (dx) {
		c = fmax(0, fmin(rs[r].n - 1, c + dx));
	}
	curkind = rs[r].kind[c];
	curindex = rs[r].index[c];
	redraw();
}

static void
keypress(XKeyEvent *e)
{
	KeySym sym;
	char text[8];
	int len = XLookupString(e, text, sizeof text - 1, &sym, NULL);

	text[len > 0 ? len : 0] = '\0';
	switch (sym) {
	case XK_Escape:
		quit();
		break;
	case XK_Down:
	case XK_j:
	case XK_Tab:
		move(0, 1);
		break;
	case XK_Up:
	case XK_k:
	case XK_ISO_Left_Tab:
		move(0, -1);
		break;
	case XK_Left:
	case XK_h:
		move(-1, 0);
		break;
	case XK_Right:
	case XK_l:
		move(1, 0);
		break;
	case XK_Return:
	case XK_KP_Enter:
	case XK_space:
		if (cursoron && curkind >= 0)
			activate(curkind, curindex);
		else
			move(0, 0);
		break;
	case XK_r:
	case XK_R:
		refresh(1);
		break;
	default:
		/* 1 to 9: the line of that number */
		if (*text >= '1' && *text <= '9' && *text - '1' < nlines) {
			cursoron = 1;
			curindex = *text - '1';
			curkind = harness(&lines[curindex]) ? H_LAUNCH : H_MARK;
			redraw();
		}
		break;
	}
}

/* ---------------------------------------------------------------- pointer */

static gboolean
showtip(gpointer data)
{
	tipid = 0;
	redraw();
	return G_SOURCE_REMOVE;
}

static int
hitat(double x, double y)
{
	int i;

	for (i = nhits - 1; i >= 0; i--)
		if (dv_in(hits[i].r, x, y))
			return i;
	return -1;
}

/* Which line the pointer is over: from its separator to its last limit. */
static int
lineat(double y)
{
	int i, line = -1;

	for (i = 0; i < nhits; i++)
		if (hits[i].kind == H_MARK && hits[i].r.y - 17 <= y)
			line = hits[i].index;
	if (line >= 0)
		for (i = 0; i < nhits; i++)
			if (hits[i].kind == H_STARTER && y >= hits[i].r.y - 60)
				return -1;
	return line;
}

static void
motion(double x, double y)
{
	int i = hitat(x, y), line = lineat(y), was = tiphit;

	px = x, py = y;
	/* the pointer moves the cursor onto what it's over, unseen until a key */
	if (i >= 0 && (hits[i].kind == H_STAR || hits[i].kind == H_LAUNCH || hits[i].kind == H_STARTER ||
	               hits[i].kind == H_MARK)) {
		curkind = hits[i].kind;
		curindex = hits[i].index;
	}
	cursoron = 0;
	engagedline = line;
	if (i != was) {
		tiphit = -1;
		if (tipid)
			g_source_remove(tipid), tipid = 0;
		if (i >= 0 && *hits[i].tip) {
			tiphit = i;
			tipid = g_timeout_add(tooltipms, showtip, NULL);
		}
	}
	redraw();
}

static void
press(XButtonEvent *e)
{
	int i;

	if (e->x < 0 || e->y < 0 || e->x >= width || e->y >= winh) {
		quit();
		return;
	}
	if (e->button != Button1)
		return;
	if ((i = hitat(e->x, e->y)) >= 0)
		activate(hits[i].kind, hits[i].index);
}

static void
xevent(XEvent *ev, void *data)
{
	switch (ev->type) {
	case Expose:
		if (!ev->xexpose.count)
			redraw();
		break;
	case KeyPress:
		keypress(&ev->xkey);
		break;
	case ButtonPress:
		press(&ev->xbutton);
		break;
	case MotionNotify:
		motion(ev->xmotion.x, ev->xmotion.y);
		break;
	case LeaveNotify:
		px = py = -1;
		engagedline = -1;
		tiphit = -1;
		redraw();
		break;
	}
}

/* ------------------------------------------------------------------ time */

/* The phrase fades out over 150 ms, changes, and fades back in over 200. */
static gboolean
fade(gpointer data)
{
	double t = dv_since(&fadefrom);

	if (t < 150) {
		metaalpha = 1 - dv_outcubic(t / 150);
	} else if (t < 350) {
		metaalpha = dv_outcubic((t - 150) / 200);
	} else {
		metaalpha = 1;
		fadeid = 0;
		redraw();
		return G_SOURCE_REMOVE;
	}
	redraw();
	return G_SOURCE_CONTINUE;
}

static gboolean
swapphrase(gpointer data)
{
	phrase++;
	return G_SOURCE_REMOVE;
}

static gboolean
nextphrase(gpointer data)
{
	if (nphrases > 1 && !fadeid) {
		dv_later(&fadefrom, 0);
		fadeid = g_timeout_add(33, fade, NULL);
		g_timeout_add(150, swapphrase, NULL);
	}
	return G_SOURCE_CONTINUE;
}

static gboolean
tick(gpointer data)
{
	redraw();
	return G_SOURCE_CONTINUE;
}

static guint reloadid;

static gboolean
reload(gpointer data)
{
	reloadid = 0;
	readrecords();
	redraw();
	return G_SOURCE_REMOVE;
}

/* A record written (moved into place) or removed: read them all once the
 * burst is over. */
static void
changed(GFileMonitor *m, GFile *f, GFile *other, GFileMonitorEvent ev, gpointer data)
{
	if (!reloadid)
		reloadid = g_timeout_add(50, reload, NULL);
}

static gboolean
stop(gpointer data)
{
	quit();
	return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ main */

static void
place(void)
{
	int x, mx, my, mw, mh;

	dv_xmonitor(dpy, screen, &mx, &my, &mw, &mh);
	x = anchor - width / 2;
	if (x > mx + mw - width - edge)
		x = mx + mw - width - edge;
	if (x < mx + edge)
		x = mx + edge;
	winx = x;
	winy = my + barheight + bargap;
}

int
main(int argc, char *argv[])
{
	const char *barx = getenv("DEVOS_BAR_X");
	char *exe;
	int i, xarg = -1, rx, ry, wx, wy, grabbed;
	unsigned int mask;
	Window dummy;
	GFile *dirfile;
	GFileMonitor *monitor;

	for (i = 1; i < argc; i++) {
		if (argv[i][0] >= '0' && argv[i][0] <= '9')
			xarg = atoi(argv[i]);
		else {
			fputs("usage: devos-agents [x]\n", stderr);
			return 2;
		}
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("devos-agents: can't open the display\n", stderr);
		return 1;
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	dv_themedefaults(&theme);
	dv_themeload(&theme);

	exe = g_file_read_link("/proc/self/exe", NULL);
	snprintf(exedir, sizeof exedir, "%s", exe ? exe : ".");
	if (strrchr(exedir, '/'))
		*strrchr(exedir, '/') = '\0';
	g_free(exe);
	snprintf(usagedir, sizeof usagedir, "%s/omarchy/agents/usage", g_get_user_state_dir());
	g_mkdir_with_parents(usagedir, 0755);
	readrecords();
	readdefault();

	XQueryPointer(dpy, root, &dummy, &dummy, &rx, &ry, &wx, &wy, &mask);
	anchor = xarg >= 0 ? xarg : barx ? atoi(barx) : rx;
	place();
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;

	dv_xvisual(dpy, screen, &vis);
	winh = 1;
	win = dv_xpopup(dpy, screen, &vis, winx, winy, width, winh, "devos-agents", "DROPDOWN_MENU");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask | LeaveWindowMask);
	XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
	surface = cairo_xlib_surface_create(dpy, win, vis.visual, width, winh);
	resize();
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, ButtonPressMask | PointerMotionMask | LeaveWindowMask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("devos-agents: can't take the keyboard\n", stderr);
		return 1;
	}

	dirfile = g_file_new_for_path(usagedir);
	if ((monitor = g_file_monitor_directory(dirfile, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL)))
		g_signal_connect(monitor, "changed", G_CALLBACK(changed), NULL);
	dv_xwatch(dpy, xevent, NULL);
	g_timeout_add(phrasems, nextphrase, NULL);
	g_timeout_add(tickms, tick, NULL);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	draw();
	refresh(0);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
