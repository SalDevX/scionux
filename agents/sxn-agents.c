/* sxn-agents: the agents panel, dropping from
 * the bar under the button that opened it.
 *
 *   sxn-agents [x]
 *
 * x is where along the bar to open (sxn-bar passes SXN_BAR_X); without
 * either, under the pointer. Escape or a click outside closes it.
 *
 * It reads the usage records that sxn-agent-usage (its collectors)
 * writes to ~/.local/state/scionux/agents/usage/, follows the folder for new
 * ones, and asks for fresh ones as it opens. A line per subscription: its
 * mark, name and plan, a meter per limit window with the time until it
 * resets, a star for the default agent and a button that starts its own.
 * An agent with several accounts (sxn-agent-account) shows a block per
 * account: ACTIVE on the one sessions use,
 * Use and Autoswitch on the others. The hero's + opens the add screen, which
 * signs in to one more in a terminal; its other button starts the default
 * agent. The hero's line rotates through what the token counts add up to,
 * and the starter tiles hand a task to the default agent.
 *
 * Signing in happens here: a second account is named first,
 * then sxn-agent-account add --events runs the CLI's login, and the panel
 * shows what it says (the state, a code to confirm in the browser, a field
 * for a code to paste back, the link to open again). While it runs the panel
 * lets go of the pointer, so the browser can be used beside it, and takes the
 * keyboard only while the pointer is over it; closing it cancels the
 * sign-in.
 *
 * An account's name is renamed in place:
 * clicking it puts a field in its place with the name selected; Enter
 * renames, Escape or a click elsewhere leaves it as it was.
 *
 * The models you run yourself (sxn-models) have lines too: one for each
 * downloaded here and one for what's chosen for Colab (any model of either
 * catalog, or Whisper alone), each with what it's doing (from the runtime
 * folder sxn-models writes, followed as it changes), a button that starts
 * or stops it, a star that makes it the default agent (model:<name>, or
 * model:colab:<name> on Colab: OpenCode on it) and a terminal button that
 * opens OpenCode on it, starting it first; the Colab line's gear opens the
 * Colab panel (sxn-colab), where its GPU and models are chosen. The add
 * screen's RUN YOUR OWN MODEL lists this Mac's catalog, the ones too large
 * for its memory dimmed, and its Colab tile opens the Colab panel.
 *
 * Left out for now: dragging lines into order, and syncing between
 * machines. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo-xlib.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <json-glib/json-glib.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "scionux.h"
#include "config.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

#define GL_AGENTS  "\U000f16a3"
#define GL_LAUNCH  "\U000f07b7"
#define GL_STAR    "\U000f04ce"
#define GL_NOSTAR  "\U000f04d2"
#define GL_NOTE    "\U000f02fd"
#define GL_ADD     "\U000f0415"
#define GL_CLOSE   "\U000f0156"
#define GL_CHECK   "\U000f012c"
#define GL_MORE    "\U000f01d8"
#define GL_PLAY    "\U000f040a"
#define GL_STOP    "\U000f04db"
#define GL_COLAB   "\U000f0493"   /* a cog: the Colab panel */

#define MAXLINES   16
#define MAXWINDOWS 8
#define MAXSCOPED  4
#define MAXACCOUNTS 6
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

/* one of several subscription accounts on an agent (the record's accounts) */
typedef struct {
	char id[48], label[64], email[128], plan[64], note[512];
	int active, stale;
	gint64 fetched;
	Limit limits[MAXWINDOWS];
	int nlimits;
} Account;

typedef struct {
	char id[32], name[64], plan[64], account[128], note[512];
	char harness[32];          /* the coding agent it opens, if installed */
	Limit limits[MAXWINDOWS];
	int nlimits, stale;
	gint64 fetched;
	cairo_surface_t *mark;
	Account accounts[MAXACCOUNTS];
	int naccounts;             /* two or more: a block per account */
	int autoswitch, threshold; /* its registry's switch mode */
	int resets;                /* Codex's free resets, and when the next lapses */
	int keyprovider;           /* runs in OpenCode, on its key */
	int hasbalance, hasspend;
	double balance, funded;    /* balance: remaining and funded */
	double spent, cap, days[31]; /* spend: amount, a monthly cap, a day each */
	int ndays, estimated, utc;
	char currency[8], spendcurrency[8], through[16];
	gint64 resetsexpire;
} Line;

/* A mark's size as drawn: its pixels over the icon scale (dv_iconscale). */
static double
markwidth(cairo_surface_t *s)
{
	double k;

	cairo_surface_get_device_scale(s, &k, &k);
	return cairo_image_surface_get_width(s) / k;
}

static double
markheight(cairo_surface_t *s)
{
	double k;

	cairo_surface_get_device_scale(s, &k, &k);
	return cairo_image_surface_get_height(s) / k;
}

static Line lines[MAXLINES];
static int nlines;
static char phrases[6][96];
static int nphrases, phrase;
static char defaultagent[64];

/* A text model sxn-models serves, from its catalogs: here (models/catalog)
 * or on a Colab GPU (models/colab/catalog), and what it's doing, from the
 * runtime folder's files (local, colab, get-<name>; a line each: the model,
 * what it's doing, a detail). An action clicked here shows at once as
 * pend, until the folder says something other than what it said then
 * (pendfrom), or for 10 s. */
#define MAXMODELS 16
typedef struct {
	char name[48], title[64], about[96], file[128], gpu[8];
	double gib, memory;        /* its download; what it takes running here */
	int remote, here;          /* on Colab; downloaded */
	int speech;                /* Whisper alone on Colab: no agent opens on it */
	char phase[16], detail[256];
	double progress;           /* a download's share */
	char pend[16], pendfrom[16];
	gint64 pendat;
} Model;

static Model models[MAXMODELS];
static int nmodels;
static int mlines[MAXMODELS], nmlines; /* the models with a line */
static char remotechosen[48];          /* the model chosen for Colab */
static char remotegpu[8], machinegpu[8]; /* the GPU chosen for Colab; the machine's */
static double memtotal;                /* this machine's memory, GiB */
static char rootdir[1024], modeldir[1024], modelstore[1024], modelconfig[1024];
static cairo_surface_t *modelmark[2], *modelsmall; /* a line's here and on Colab; the list's */
static int armed = -1;                 /* the model whose Remove asks again */
static guint armid;

/* ------------------------------------------------------------------- view */

enum { H_MARK, H_STAR, H_LAUNCH, H_STARTER, H_LIMIT, H_NOTE, H_PLAN, H_ACCOUNT, H_USE, H_AUTO,
       H_ADD, H_HEROLAUNCH, H_CHOICE, H_PASTELINK, H_REOPEN, H_FIELDOK, H_RENAME, H_SPEND,
       H_MMARK, H_MPLAY, H_MSTAR, H_MLAUNCH, H_MREMOVE, H_MPICK, H_MSTATE, H_MCOLAB };

/* the add screen's subscriptions, the ones sxn-agent-account signs in to */
/* The add screen's tiles in three groups:
 * subscriptions and pay as you go, each ending in More, which lists the
 * ones that sign in with a key, and for pay as you go any other provider
 * OpenCode signs in to (in a terminal, OpenCode's own picker); then the
 * models of your own: This Mac lists its catalog, Colab GPU opens the
 * Colab panel. */
enum { G_SUB, G_PAYG, G_RUN, G_MORESUB, G_MOREPAYG, G_MORELOCAL, G_MORECOLAB };
typedef struct {
	const char *id, *name;
	int group, more; /* more: the group a More tile opens, or -1 */
} Choice;
static const Choice choices[] = {
	{ "claude", "Claude", G_SUB, -1 },
	{ "codex", "Codex", G_SUB, -1 },
	{ "grok", "Grok", G_SUB, -1 },
	{ "more-subscriptions", "More", G_SUB, G_MORESUB },
	{ "fireworks", "Fireworks", G_PAYG, -1 },
	{ "openrouter", "OpenRouter", G_PAYG, -1 },
	{ "more-providers", "More", G_PAYG, G_MOREPAYG },
	{ "local", "This Mac", G_RUN, G_MORELOCAL },
	{ "colab", "Colab GPU", G_RUN, G_MORECOLAB },
	{ "minimax", "MiniMax", G_MORESUB, -1 },
	{ "synthetic", "Synthetic", G_MORESUB, -1 },
	{ "zai", "Z.ai", G_MORESUB, -1 },
	{ "deepseek", "DeepSeek", G_MOREPAYG, -1 },
	{ "opencode-other", "Another provider in OpenCode\u2026", G_MOREPAYG, -1 },
};
static cairo_surface_t *choicemarks[LENGTH(choices)], *choicesmall[LENGTH(choices)];
static int addmore = -1; /* the More list open */
static int addkeyentry;  /* the field takes an API key */
static char pastehint[256];
static int adding;

/* the add screen's stages: the subscriptions, naming
 * a second account, its sign-in running, and a failed one */
enum { ADD_PICK, ADD_NAME, ADD_RUNNING, ADD_ERROR, ADD_MORE };
static int addstage, addchoice = -1;
static char addchecks[LENGTH(choices)][16]; /* add --check: first, additional, missing */
static char addfield[256];                  /* the name, or the code to paste */
static char addstatus[256], addcode[32], addurl[2048], addresult[512];
static int addphase;                        /* the sign-in has said what to do */
static int addneedspaste, addchecking, addprivate;
static int kbdheld;                         /* the keyboard, while signing in */
static GSubprocess *addproc;
static cairo_surface_t *setupmark;

/* the account being renamed, by provider and id, since lines are re-read
 * from the records while it's edited; its text, selected whole at first */
static char renameprov[32], renameacct[48], renametext[64];
static int renamesel;
static Cursor ptrcursor, ibeam;

typedef struct {
	DvRect r;
	int kind, index;
	char tip[512];
} Hit;

static Hit hits[256];
static int nhits;

/* the keyboard cursor: a kind and index (H_MARK, H_STAR, H_LAUNCH with a
 * line, H_STARTER with a tile), shown once a key or the pointer moves it */
static int curkind = -1, curindex = -1, cursoron;
static int engagedline = -1;         /* the line the pointer is over */

static Display *dpy;
static int screen;
static Window root, win;
static DvVisual vis;
static double xk = 1;                /* on X: the session's scale (dv_xscale), pixels to a unit */
static DvTheme theme;
static cairo_surface_t *surface;
static int winx, winy, winh, anchor;
static double ox, oy, cw;
static double px = -1, py = -1;
static int tiphit = -1;
static guint tipid, redrawid, fadeid;

/* Wayland: a surface over the output, the card drawn in its rectangle at
 * winx, winy, so that a click outside it is seen and closes it */
static DvWl *wl;
static DvWsurface *wsurf;
static int anchorset, outh;
static int regionset[4];     /* the input region while a sign-in runs: the card */
static struct timespec fadefrom;
static double metaalpha = 1;
static char usagedir[1024], exedir[1024];

static void redraw(void);
static void findharness(Line *l);
static void readmoney(Line *l, JsonObject *rec);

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
readlimits(Limit *limits, int *nlimits, JsonObject *rec)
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
	*nlimits = 0;
	for (i = 0; i < n; i++)
		if (!g_regex_match_simple("^.+ (Session|Weekly|Monthly)$", all[i].title, 0, 0))
			limits[(*nlimits)++] = all[i];
	for (i = 0; i < n; i++) {
		if (!g_regex_match_simple("^.+ (Session|Weekly|Monthly)$", all[i].title, 0, 0))
			continue;
		sp = strrchr(all[i].title, ' ');
		for (base = -1, j = 0; j < *nlimits; j++)
			if (!strcmp(limits[j].title, sp + 1))
				base = j;
		if (base >= 0 && limits[base].nscoped < MAXSCOPED) {
			Limit *b = &limits[base];

			snprintf(b->scoped[b->nscoped].title, sizeof b->scoped[0].title, "%.*s",
			         (int)(sp - all[i].title), all[i].title);
			b->scoped[b->nscoped++].percent = all[i].percent;
		} else if (base < 0 && *nlimits < MAXWINDOWS) {
			limits[(*nlimits)++] = all[i];
		}
	}
}

/* A model's friendly name: claude-opus-4-8 is Opus 4.8. */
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
loadmarksize(const char *id, int size)
{
	char path[2048];
	double lum = 0.2126 * theme.bg[0] + 0.7152 * theme.bg[1] + 0.0722 * theme.bg[2];
	cairo_surface_t *s = NULL;

	/* a twin drawn dark, for a light background, where there is one */
	if (lum > 0.5) {
		snprintf(path, sizeof path, "%s/marks/%s-light.svg", exedir, id);
		s = dv_iconfile(path, size, 0);
	}
	if (!s) {
		snprintf(path, sizeof path, "%s/marks/%s.svg", exedir, id);
		s = dv_iconfile(path, size, 0);
	}
	return s;
}

static cairo_surface_t *
loadmark(const char *id)
{
	return loadmarksize(id, DV_HEADING);
}

/* usageNote: what keeps the numbers from being current */
static void
readnote(char *note, size_t size, JsonObject *o, int stale)
{
	*note = '\0';
	if (*str(o, "usageStatusText") || (stale && *str(o, "authHelpText")))
		snprintf(note, size, "%s", *str(o, "authHelpText") ? str(o, "authHelpText") : str(o, "usageStatusText"));
}

/* An agent's accounts, when it has several: each with its own limits, plan
 * and sign-in; the switch mode comes from sxn-agent-account's registry. */
static void
readaccounts(Line *l, JsonObject *rec)
{
	JsonArray *a = arr(rec, "accounts");
	JsonParser *p;
	char *path;
	int i;

	l->naccounts = 0;
	l->autoswitch = 0;
	l->threshold = 95;
	if (!a || json_array_get_length(a) < 2)
		return;
	for (i = 0; i < (int)json_array_get_length(a) && l->naccounts < MAXACCOUNTS; i++) {
		JsonObject *e = json_array_get_object_element(a, i);
		Account *c;

		if (!e || !*str(e, "id"))
			continue;
		c = &l->accounts[l->naccounts++];
		memset(c, 0, sizeof *c);
		snprintf(c->id, sizeof c->id, "%s", str(e, "id"));
		snprintf(c->label, sizeof c->label, "%s", *str(e, "label") ? str(e, "label") : str(e, "id"));
		snprintf(c->email, sizeof c->email, "%s", str(e, "email"));
		snprintf(c->plan, sizeof c->plan, "%s", str(e, "plan"));
		c->active = num(e, "active") != 0;
		c->stale = num(e, "stale") != 0;
		c->fetched = (gint64)num(e, "fetchedAt");
		readnote(c->note, sizeof c->note, e, c->stale);
		readlimits(c->limits, &c->nlimits, e);
	}
	path = g_strdup_printf("%s/scionux/agents/accounts/%s.json", g_get_user_state_dir(), l->id);
	p = json_parser_new();
	if (json_parser_load_from_file(p, path, NULL) && JSON_NODE_HOLDS_OBJECT(json_parser_get_root(p))) {
		JsonObject *r = json_node_get_object(json_parser_get_root(p));

		l->autoswitch = !strcmp(str(r, "switch"), "auto");
		if (num(r, "threshold") > 0)
			l->threshold = (int)num(r, "threshold");
	}
	g_object_unref(p);
	g_free(path);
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
		hasdata = obj(rec, "balance") || obj(rec, "spend") ||
		          num(rec, "totalPrompts") > 0 || num(rec, "totalSessions") > 0 || num(rec, "activeDays") > 0 ||
		          num(rec, "todayPrompts") > 0 || num(rec, "todaySessions") > 0 ||
		          (arr(rec, "limits") && json_array_get_length(arr(rec, "limits"))) ||
		          (num(rec, "ready") && *str(rec, "tierLabel"));
		hassub = obj(rec, "balance") || obj(rec, "spend") ||
		         (arr(rec, "limits") && json_array_get_length(arr(rec, "limits"))) || *str(rec, "tierLabel") ||
		         (arr(rec, "accounts") && json_array_get_length(arr(rec, "accounts")) > 1);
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
			readnote(l->note, sizeof l->note, rec, l->stale);
			readlimits(l->limits, &l->nlimits, rec);
			readaccounts(l, rec);
			/* with several accounts the plans are the accounts' own */
			if (l->naccounts)
				*l->plan = '\0';
			if (obj(rec, "resetCredits")) {
				l->resets = (int)num(obj(rec, "resetCredits"), "available");
				l->resetsexpire = parsetime(str(obj(rec, "resetCredits"), "nextExpiresAt"));
			}
			readmoney(l, rec);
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

/* ---------------------------------------------------------------- models */

static int hasopencode;

/* Qwen3.5 4B from qwen3.5-4b, as sxn-agent names it for OpenCode: the
 * words that are sizes (4b, a3b) in capitals, the first letter too. */

/* A catalog's text models: name, kind, file, url, size, about, and the
 * memory one takes here or the GPU it takes on Colab. twin: this machine's
 * catalog read as Colab's, whose GPUs run its models too (on a T4). */
static void
readcatalog(const char *path, int remote, int twin)
{
	DvModelEntry e[MAXMODELS];
	int i, n = dv_catalog(path, e, MAXMODELS);

	for (i = 0; i < n && nmodels < MAXMODELS; i++) {
		Model *m;

		if (strcmp(e[i].kind, "text"))
			continue;
		m = &models[nmodels++];
		memset(m, 0, sizeof *m);
		g_strlcpy(m->name, e[i].name, sizeof m->name);
		g_strlcpy(m->file, e[i].file, sizeof m->file);
		m->gib = e[i].gib;
		g_strlcpy(m->about, e[i].about, sizeof m->about);
		m->remote = remote;
		if (remote && !twin)
			g_strlcpy(m->gpu, e[i].last, sizeof m->gpu);
		else if (!remote)
			m->memory = g_ascii_strtod(e[i].last, NULL);
		if (remote && !*m->gpu)
			snprintf(m->gpu, sizeof m->gpu, "T4");
		dv_modeltitle(m->name, m->title, sizeof m->title);
	}
}

/* The catalogs beside this folder, where sxn-models keeps its state, and
 * this machine's memory, read once. */
static void
readcatalogs(void)
{
	char *path, *text = NULL, *prog;
	long kb;

	path = g_path_get_dirname(exedir);
	snprintf(rootdir, sizeof rootdir, "%s", path);
	g_free(path);
	snprintf(modeldir, sizeof modeldir, "%s/sxn-models", g_get_user_runtime_dir());
	snprintf(modelstore, sizeof modelstore, "%s/.local/share/scionux/models", g_get_home_dir());
	snprintf(modelconfig, sizeof modelconfig, "%s/.config/scionux/models", g_get_home_dir());
	path = g_build_filename(rootdir, "models", "catalog", NULL);
	readcatalog(path, 0, 0);
	g_free(path);
	path = g_build_filename(rootdir, "models", "colab", "catalog", NULL);
	readcatalog(path, 1, 0);
	g_free(path);
	path = g_build_filename(rootdir, "models", "catalog", NULL);
	readcatalog(path, 1, 1);
	g_free(path);
	/* Whisper alone on Colab, sxn-models' none */
	if (nmodels < MAXMODELS) {
		Model *m = &models[nmodels++];

		memset(m, 0, sizeof *m);
		snprintf(m->name, sizeof m->name, "none");
		snprintf(m->title, sizeof m->title, "Whisper alone");
		snprintf(m->gpu, sizeof m->gpu, "T4");
		m->remote = m->speech = 1;
	}
	if (g_file_get_contents("/proc/meminfo", &text, NULL, NULL)) {
		char *line = strstr(text, "MemTotal:");

		if (line && sscanf(line, "MemTotal: %ld kB", &kb) == 1)
			memtotal = kb / 1048576.0;
		g_free(text);
	}
	if ((prog = g_find_program_in_path("opencode")))
		hasopencode = 1;
	g_free(prog);
}

/* A model by sxn-agent's id: <name> (here first), or colab:<name>. */
static int
findmodel(const char *id)
{
	int i, remote = g_str_has_prefix(id, "colab:");
	const char *name = remote ? id + 6 : id;

	for (i = 0; i < nmodels; i++)
		if (!strcmp(models[i].name, name) && (!remote || models[i].remote) && !models[i].speech)
			return i;
	return -1;
}

/* A job's file in the runtime folder: the model, what it's doing, a detail. */
static int
readjob(const char *job, char *model, size_t msize, char *phase, size_t psize, char *detail, size_t dsize)
{
	char *path = g_build_filename(modeldir, job, NULL), *text = NULL, **f;
	int ok = 0;

	*model = *phase = *detail = '\0';
	if (g_file_get_contents(path, &text, NULL, NULL)) {
		g_strchomp(text);
		f = g_strsplit(text, "\t", 3);
		if (f[0] && f[1]) {
			snprintf(model, msize, "%s", f[0]);
			snprintf(phase, psize, "%s", f[1]);
			snprintf(detail, dsize, "%s", f[2] ? f[2] : "");
			ok = 1;
		}
		g_strfreev(f);
	}
	g_free(text);
	g_free(path);
	return ok;
}

/* Whether the curl a download runs is still there: one killed leaves its
 * file saying it downloads. */
static int
fetching(const Model *m)
{
	char *path = g_strdup_printf("%s/.get-%s.pid", modeldir, m->name), *text = NULL;
	int alive = 0;
	long pid;

	if (g_file_get_contents(path, &text, NULL, NULL) && (pid = atol(text)) > 0)
		alive = kill((pid_t)pid, 0) == 0 || errno == EPERM;
	g_free(text);
	g_free(path);
	return alive;
}

/* What a model is doing as shown: what was clicked, until answered. */
static const char *
shown(const Model *m)
{
	return *m->pend ? m->pend : m->phase;
}

/* It runs, or is on its way to. */
static int
modelup(const Model *m)
{
	const char *ph = shown(m);

	return !strcmp(ph, "running") || !strcmp(ph, "loading") || !strcmp(ph, "starting") || !strcmp(ph, "asking") ||
	       !strcmp(ph, "setup") || !strcmp(ph, "reconnecting");
}

/* On its way somewhere the button can't change: downloading, stopping. */
static int
modelpassing(const Model *m)
{
	const char *ph = shown(m);

	return !strcmp(ph, "downloading") || !strcmp(ph, "stopping") || !strcmp(ph, "releasing") ||
	       !strcmp(ph, "removing") || !strcmp(ph, "forgetting");
}

/* Room in this machine's memory, with 4 GB left for the rest. */
static int
modelfits(const Model *m)
{
	return m->remote || m->memory <= 0 || memtotal <= 0 || m->memory + 4 <= memtotal;
}

/* The id sxn-agent knows a model by: model:<name>, model:colab:<name> on
 * Colab (model:<name> too there, from before, for one only Colab has). */
static int
modeldefault(const Model *m)
{
	const char *id = defaultagent + 6;
	int i;

	if (!g_str_has_prefix(defaultagent, "model:") || m->speech)
		return 0;
	if (!m->remote)
		return !strcmp(id, m->name);
	if (g_str_has_prefix(id, "colab:"))
		return !strcmp(id + 6, m->name);
	for (i = 0; i < nmodels; i++)
		if (!models[i].remote && !strcmp(models[i].name, m->name))
			return 0;
	return !strcmp(id, m->name);
}

static void
modelid(const Model *m, char *out, size_t size)
{
	snprintf(out, size, "%s%s", m->remote ? "colab:" : "", m->name);
}

/* The GPU a Colab line runs on: the machine's while it's up, else the one
 * chosen unless the model needs a larger one. */
static const char *
colabgpu(const Model *m)
{
	static const char *order[] = { "T4", "L4", "A100", "H100", "G4" };
	int i, chosen = -1, need = -1;

	if (modelup(m) && *machinegpu)
		return machinegpu;
	for (i = 0; i < (int)LENGTH(order); i++) {
		if (!strcmp(remotegpu, order[i]))
			chosen = i;
		if (!strcmp(m->gpu, order[i]))
			need = i;
	}
	return chosen > need ? remotegpu : m->gpu;
}

/* What each model is doing, and which have lines: here, those downloaded
 * or on their way; on Colab, the one chosen and any the folder names. */
static void
readmodels(void)
{
	char model[48], phase[16], detail[256], lmodel[48], lphase[16], ldetail[256];
	char cmodel[48], cphase[16], cdetail[256], job[64], *path, *text = NULL;
	struct stat st;
	int i;

	readjob("local", lmodel, sizeof lmodel, lphase, sizeof lphase, ldetail, sizeof ldetail);
	readjob("colab", cmodel, sizeof cmodel, cphase, sizeof cphase, cdetail, sizeof cdetail);
	*remotechosen = '\0';
	path = g_build_filename(modelconfig, "remote-text", NULL);
	if (g_file_get_contents(path, &text, NULL, NULL))
		snprintf(remotechosen, sizeof remotechosen, "%s", g_strstrip(text));
	g_free(text);
	g_free(path);
	*remotegpu = *machinegpu = '\0';
	path = g_build_filename(modelconfig, "remote-gpu", NULL);
	text = NULL;
	if (g_file_get_contents(path, &text, NULL, NULL))
		snprintf(remotegpu, sizeof remotegpu, "%s", g_strstrip(text));
	g_free(text);
	g_free(path);
	/* the runtime folder's colab-machine: its GPU first */
	path = g_build_filename(modeldir, "colab-machine", NULL);
	text = NULL;
	if (g_file_get_contents(path, &text, NULL, NULL))
		snprintf(machinegpu, sizeof machinegpu, "%.*s", (int)strcspn(text, "\t\n"), text);
	g_free(text);
	g_free(path);

	nmlines = 0;
	for (i = 0; i < nmodels; i++) {
		Model *m = &models[i];

		*m->phase = *m->detail = '\0';
		m->progress = 0;
		if (m->remote) {
			if (!strcmp(cmodel, m->name)) {
				snprintf(m->phase, sizeof m->phase, "%s", cphase);
				snprintf(m->detail, sizeof m->detail, "%s", cdetail);
			}
		} else {
			char *file = g_build_filename(modelstore, m->file, NULL), *part = g_strconcat(file, ".part", NULL);

			m->here = stat(file, &st) == 0;
			snprintf(job, sizeof job, "get-%s", m->name);
			if (readjob(job, model, sizeof model, phase, sizeof phase, detail, sizeof detail)) {
				if (!strcmp(phase, "downloading") && !fetching(m)) {
					snprintf(phase, sizeof phase, "failed");
					snprintf(detail, sizeof detail, "The download stopped");
				}
				snprintf(m->phase, sizeof m->phase, "%s", phase);
				snprintf(m->detail, sizeof m->detail, "%s", detail);
				if (stat(part, &st) == 0 && m->gib > 0)
					m->progress = fmin(1, st.st_size / (m->gib * 1073741824.0));
			} else if (!strcmp(lmodel, m->name)) {
				snprintf(m->phase, sizeof m->phase, "%s", lphase);
				snprintf(m->detail, sizeof m->detail, "%s", ldetail);
			}
			g_free(file);
			g_free(part);
		}
		/* what was clicked shows until the folder says something new */
		if (*m->pend && (strcmp(m->phase, m->pendfrom) || g_get_monotonic_time() - m->pendat > 10 * G_USEC_PER_SEC))
			*m->pend = '\0';
		if (*m->phase || (*m->pend && strcmp(m->pend, "removing") && strcmp(m->pend, "forgetting")) ||
		    (m->remote ? !strcmp(m->name, remotechosen) : m->here))
			mlines[nmlines++] = i;
	}
}

/* sxn-agent's default, as long as it's installed: a model's is OpenCode on it */
static void
readdefault(void)
{
	char *path = g_build_filename(g_get_user_config_dir(), "scionux", "agent", NULL), *text = NULL, *prog;

	*defaultagent = '\0';
	if (g_file_get_contents(path, &text, NULL, NULL)) {
		g_strstrip(text);
		if (g_str_has_prefix(text, "model:")) {
			if (hasopencode && findmodel(text + 6) >= 0)
				snprintf(defaultagent, sizeof defaultagent, "%s", text);
		} else if ((prog = g_find_program_in_path(text))) {
			snprintf(defaultagent, sizeof defaultagent, "%s", text);
			g_free(prog);
		}
		g_free(text);
	}
	g_free(path);
}

/* A prepaid balance and the spend, as the record keeps them. */
static void
readmoney(Line *l, JsonObject *rec)
{
	JsonObject *b = obj(rec, "balance"), *sp = obj(rec, "spend");
	JsonArray *days;
	int i, n;

	if ((l->hasbalance = b != NULL)) {
		l->balance = num(b, "remaining");
		l->funded = num(b, "funded");
		snprintf(l->currency, sizeof l->currency, "%s", str(b, "currency"));
	}
	if ((l->hasspend = sp != NULL)) {
		l->spent = num(sp, "amount");
		l->cap = num(sp, "cap");
		l->estimated = num(sp, "estimated") != 0;
		l->utc = num(sp, "utc") != 0;
		snprintf(l->spendcurrency, sizeof l->spendcurrency, "%s", str(sp, "currency"));
		snprintf(l->through, sizeof l->through, "%s", str(sp, "through"));
		days = arr(sp, "days");
		n = days ? (int)json_array_get_length(days) : 0;
		/* the last 31 at most, ending on the record's day */
		for (i = n > 31 ? n - 31 : 0, l->ndays = 0; i < n; i++)
			l->days[l->ndays++] = json_node_get_double(json_array_get_element(days, i));
	}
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
	/* a provider OpenCode runs on its key opens there (opensInAgent) */
	for (i = 0; i < (int)LENGTH(keyproviders); i++)
		if (!strcmp(keyproviders[i], l->id))
			l->keyprovider = 1;
	if (l->keyprovider && (prog = g_find_program_in_path("opencode"))) {
		g_free(prog);
		snprintf(l->harness, sizeof l->harness, "opencode");
		return;
	}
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

/* CompactLimit: title, meter, time left; the exact share in its tooltip.
 * note is the line's or account's, shown in the first row's time slot when
 * there's no time to show. */
static double
limitrow(cairo_t *cr, const Limit *w, int stale, gint64 fetched, const char *note, int first, int hitid,
         double y, int draw)
{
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
	} else if (first && note && *note) {
		DvRect r = { ox + cw - dv_textwidth(cr, font, GL_NOTE, DV_CAPTION, PANGO_WEIGHT_NORMAL), y, 0,
		             dv_textheight(cr, font, DV_CAPTION) };

		r.w = ox + cw - r.x;
		dv_darker(cr, theme.fg, 1.55, 1);
		dv_label(cr, font, GL_NOTE, DV_CAPTION, PANGO_WEIGHT_NORMAL, r.x, y + (h - r.h) / 2, 0, DV_LEFT);
		addhit(r, H_NOTE, -1, note);
	}

	/* the tooltip: used and reset, how old kept numbers are, the scoped */
	g = g_string_new("");
	if (left > 0) {
		duration(left, d, sizeof d);
		g_string_append_printf(g, "%s: %.0f%% used · resets in %s", w->title, round(w->percent * 100), d);
	} else {
		g_string_append_printf(g, "%s: %.0f%% used", w->title, round(w->percent * 100));
	}
	if (stale) {
		gint64 since = nowms() - fetched;

		if (fetched > 0 && since > 60000) {
			duration(since, d, sizeof d);
			snprintf(age, sizeof age, "Last updated %s ago", d);
		} else {
			snprintf(age, sizeof age, fetched > 0 ? "Last updated less than a minute ago"
			                                         : "Last updated time unavailable");
		}
		g_string_append_printf(g, "\n%s", age);
	}
	for (i = 0; i < w->nscoped; i++)
		g_string_append_printf(g, "\n%s %s: %.0f%% used", w->scoped[i].title, w->title,
		                       round(w->scoped[i].percent * 100));
	snprintf(tip, sizeof tip, "%s", g->str);
	g_string_free(g, TRUE);
	addhit((DvRect){ ox, y, cw, h }, H_LIMIT, hitid, tip);
	return h;
}

/* Text wrapped to w, in the colour set; returns its height. */
static double
wrapped(cairo_t *cr, const char *text, int px, int weight, double x, double y, double w, int draw)
{
	PangoLayout *l = dv_text(cr, font, text, px, weight);
	PangoRectangle ink, log;

	pango_layout_set_width(l, (int)(w * PANGO_SCALE));
	pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
	pango_layout_get_extents(l, &ink, &log);
	if (draw) {
		cairo_move_to(cr, x, y);
		pango_cairo_show_layout(cr, l);
	}
	g_object_unref(l);
	return ceil(log.height / (double)PANGO_SCALE);
}

/* TextLink: caption-sized, dim until hot (underlined then), or bold in the
 * accent while it's the current choice. Returns its width. */
static double
textlink(cairo_t *cr, const char *text, double right, double y, int hot, int current, int kind, int index,
         const char *tip, int draw)
{
	int weight = current ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL;
	double w = dv_textwidth(cr, font, text, DV_CAPTION, weight), h = dv_textheight(cr, font, DV_CAPTION);
	DvRect r = { right - w - 4, y - 4, w + 8, h + 8 };

	if (!draw)
		return w;
	hot = hot || dv_in(r, px, py);
	if (current)
		dv_rgba(cr, theme.accent, 1);
	else if (hot)
		dv_rgba(cr, theme.fg, 1);
	else
		dv_darker(cr, theme.fg, 1.55, 1);
	dv_label(cr, font, text, DV_CAPTION, weight, right - w, y, 0, DV_LEFT);
	if (hot && !current) {
		double base = y + textbaseline(cr, DV_CAPTION, weight) + 1.5;

		cairo_rectangle(cr, right - w, round(base), w, 1);
		cairo_fill(cr);
	}
	/* the link answers 4px around it */
	addhit(r, kind, index, tip);
	return w;
}

/* AccountHeader: the name (bold while sessions use it), its plan, and on
 * the right ACTIVE or the links: Use, and Autoswitch beside it while the
 * line is hovered or picked, in its place while it's on. */
static int
renaming(const Line *l, const Account *a)
{
	return *renameacct && !strcmp(renameprov, l->id) && !strcmp(renameacct, a->id);
}

static double
accounthead(cairo_t *cr, int li, int ai, double y, int draw)
{
	Line *l = &lines[li];
	Account *a = &l->accounts[ai];
	int id = li * MAXACCOUNTS + ai, picked = cursoron && (curkind == H_USE || curkind == H_AUTO) && curindex == id;
	double nameh = dv_textheight(cr, font, DV_BODY), capth = dv_textheight(cr, font, DV_CAPTION);
	double h = fmax(nameh, capth), right = ox + cw, x, w, by;
	DvRect row = { ox, y, cw, h };
	int hover = dv_in(row, px, py), useshown, autoshown;
	char tip[96];

	if (renaming(l, a))
		h = fmax(h, dv_fieldheight(cr, font, 1));
	if (!draw)
		return h;
	by = y + (h - nameh) / 2 + textbaseline(cr, DV_BODY, a->active ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL) -
	     textbaseline(cr, DV_CAPTION, PANGO_WEIGHT_NORMAL);
	if (a->active) {
		w = dv_textwidth(cr, font, "ACTIVE", DV_CAPTION, PANGO_WEIGHT_BOLD);
		dv_rgba(cr, theme.accent, 1);
		dv_label(cr, font, "ACTIVE", DV_CAPTION, PANGO_WEIGHT_BOLD, right - w, by, 0, DV_LEFT);
		right -= w;
	} else {
		autoshown = l->autoswitch || hover || picked;
		useshown = !l->autoswitch || hover || picked;
		if (useshown) {
			right -= textlink(cr, picked && curkind == H_USE ? "Use \u23ce" : "Use", right, by,
			                  lit(H_USE, id), 0, H_USE, id, NULL, 1);
			right -= 12;
		}
		if (autoshown) {
			snprintf(tip, sizeof tip, l->autoswitch ? "Stop switching automatically"
			                                        : "Switch here automatically at %d%%", l->threshold);
			right -= textlink(cr, picked && curkind == H_AUTO ? "Autoswitch \u23ce" : "Autoswitch", right, by,
			                  lit(H_AUTO, id), l->autoswitch, H_AUTO, id, tip, 1);
		}
	}
	right -= 8;

	x = ox;
	if (renaming(l, a)) {
		/* a text field at 4 by 1 padding, from the name to the links */
		double fh = dv_fieldheight(cr, font, 1), tw;
		DvRect f = { ox, round(y + (h - fh) / 2), right - ox, fh };

		dv_fieldpad(cr, &theme, font, f, 4, 4, renametext, NULL, 0, renamesel ? DV_HOT : DV_FOCUS);
		if (renamesel && *renametext) {
			/* the selection over the whole name, as selectAll() shows it */
			tw = fmin(dv_textwidth(cr, font, renametext, DV_BODY, PANGO_WEIGHT_NORMAL), f.w - 12);
			dv_rgba(cr, theme.accent, 0.35);
			cairo_rectangle(cr, f.x + 5, f.y + 2, tw, f.h - 4);
			cairo_fill(cr);
		}
		addhit(f, H_RENAME, id, "");
		return h;
	}
	dv_rgba(cr, picked ? theme.accent : theme.fg, 1);
	w = dv_label(cr, font, a->label, DV_BODY, a->active ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, x,
	             y + (h - nameh) / 2, fmin(cw * 0.6, right - x), DV_LEFT);
	if (dv_in((DvRect){ x, y, w, h }, px, py)) {
		/* underlined under the pointer: a click edits it */
		cairo_rectangle(cr, x, round(y + (h - nameh) / 2 + textbaseline(cr, DV_BODY, PANGO_WEIGHT_NORMAL)) + 1.5, w, 1);
		cairo_fill(cr);
	}
	addhit((DvRect){ x, y, w, h }, H_ACCOUNT, id, a->email);
	x += w;
	if (*a->plan && x + 8 < right) {
		char plan[96];

		snprintf(plan, sizeof plan, "\u00b7 %s", a->plan);
		x += 8;
		dv_darker(cr, theme.fg, 1.55, 1);
		x += dv_label(cr, font, plan, DV_CAPTION, PANGO_WEIGHT_NORMAL, x, by, right - x, DV_LEFT);
	}
	if (*a->note && x + 8 < right) {
		x += 8;
		dv_darker(cr, theme.fg, 1.55, 1);
		w = dv_label(cr, font, GL_NOTE, DV_CAPTION, PANGO_WEIGHT_NORMAL, x, by, 0, DV_LEFT);
		addhit((DvRect){ x, by, w, capth }, H_NOTE, -1, a->note);
	}
	return h;
}

/* formatMoney: $, € and £ by sign, other currencies by code */
static void
money(double v, const char *currency, char *out, size_t size)
{
	const char *c = *currency ? currency : "USD";
	char code[8];
	int i;

	for (i = 0; c[i] && i < 7; i++)
		code[i] = g_ascii_toupper(c[i]);
	code[i] = '\0';
	if (!isfinite(v))
		v = 0;
	if (!strcmp(code, "USD"))
		snprintf(out, size, "$%.2f", v);
	else if (!strcmp(code, "EUR"))
		snprintf(out, size, "\u20ac%.2f", v);
	else if (!strcmp(code, "GBP"))
		snprintf(out, size, "\u00a3%.2f", v);
	else
		snprintf(out, size, "%s %.2f", code, v);
}

/* Balance: what's left, filling a meter with what's been spent when the
 * record says how much was put in, in the urgent colour at its last 10%. */
static double
balancerow(cairo_t *cr, const Line *l, double y, int draw)
{
	double h = dv_textheight(cr, font, DV_BODYSMALL), titlew = cw * LABELRATIO;
	double valuew = ceil(dv_textwidth(cr, font, "00h 00m", DV_BODYSMALL, PANGO_WEIGHT_NORMAL));
	int alarming = l->funded > 0 && l->balance / l->funded <= 0.1;
	char v[48];

	if (!draw)
		return h;
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, "Balance", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox, y, titlew, DV_LEFT);
	money(l->balance, l->currency, v, sizeof v);
	valuew = fmax(valuew, dv_textwidth(cr, font, v, DV_BODYSMALL, PANGO_WEIGHT_NORMAL));
	if (l->funded > 0)
		dv_meter(cr, &theme, ox + titlew, round(y + (h - METERH) / 2), ox + cw - valuew - 20 - (ox + titlew), METERH,
		         1 - l->balance / l->funded, alarming);
	if (alarming)
		dv_rgba(cr, theme.urgent, 1);
	else
		dv_darker(cr, theme.fg, 1.55, 1);
	dv_label(cr, font, v, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox + cw, y, 0, DV_RIGHT);
	return h;
}

/* The date of one of the spend's days, the last being the record's own. */
static void
spendday(const Line *l, int i, char *out, size_t size)
{
	GDateTime *last = NULL, *day;
	int y, m, d;

	if (sscanf(l->through, "%d-%d-%d", &y, &m, &d) == 3)
		last = g_date_time_new_local(y, m, d, 12, 0, 0);
	if (!last)
		last = g_date_time_new_now_local();
	day = g_date_time_add_days(last, -(l->ndays - 1 - i));
	snprintf(out, size, "%d %s", g_date_time_get_day_of_month(day),
	         (const char *[]){ "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov",
	                           "Dec" }[g_date_time_get_month(day) - 1]);
	g_date_time_unref(day);
	g_date_time_unref(last);
}

/* Spend: against a monthly cap, this month's meter; without one, a bar for
 * each of the last 30 days, scaled to the busiest, standing on the title's
 * baseline, the one under the pointer lit and named in its tooltip. */
static double
spendrow(cairo_t *cr, const Line *l, int li, double y, int draw)
{
	double h = dv_textheight(cr, font, DV_BODYSMALL), titlew = cw * LABELRATIO;
	double valuew = ceil(dv_textwidth(cr, font, "00h 00m", DV_BODYSMALL, PANGO_WEIGHT_NORMAL));
	double base = textbaseline(cr, DV_BODYSMALL, PANGO_WEIGHT_NORMAL), busiest = 0, x0, w, bw, gap = 2, stub = 2;
	int alarming = l->cap > 0 && l->spent / l->cap >= 0.9, i;
	char v[112], a[48], c[48], tip[96], day[16];

	if (!draw)
		return h;
	dv_rgba(cr, theme.fg, 1);
	dv_label(cr, font, l->cap > 0 ? "This month" : "Last 30 days", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox, y, titlew,
	         DV_LEFT);
	money(l->spent, l->spendcurrency, a, sizeof a);
	if (l->estimated)
		snprintf(v, sizeof v, "\u2248 %s", a);
	else if (l->cap > 0)
		money(l->cap, l->spendcurrency, c, sizeof c), snprintf(v, sizeof v, "%s of %s", a, c);
	else
		snprintf(v, sizeof v, "%s", a);
	valuew = fmax(valuew, dv_textwidth(cr, font, v, DV_BODYSMALL, PANGO_WEIGHT_NORMAL));
	x0 = ox + titlew;
	w = ox + cw - valuew - 20 - x0;
	if (l->cap > 0) {
		dv_meter(cr, &theme, x0, round(y + (h - METERH) / 2), w, METERH, l->spent / l->cap, alarming);
	} else if (l->ndays > 0) {
		for (i = 0; i < l->ndays; i++)
			busiest = fmax(busiest, l->days[i]);
		bw = (w - gap * (l->ndays - 1)) / l->ndays;
		for (i = 0; i < l->ndays; i++) {
			double bx = x0 + i * (bw + gap), cost = l->days[i];
			double bh = cost > 0 && busiest > 0 ? fmax(stub, base * cost / busiest) : stub;
			DvRect col = { bx - gap / 2, y, bw + gap, h };
			int hot = dv_in(col, px, py);

			dv_roundrect(cr, bx, y + base - bh, bw, bh, fmin(bw, bh) / 2);
			if (hot)
				dv_rgba(cr, theme.accent, 1);
			else
				dv_rgba(cr, theme.fg, cost > 0 ? 1 : DV_FILLCHOSEN);
			cairo_fill(cr);
			spendday(l, i, day, sizeof day);
			money(cost, l->spendcurrency, c, sizeof c);
			snprintf(tip, sizeof tip, l->estimated ? "%s: \u2248 %s" : "%s: %s", day, c);
			addhit(col, H_SPEND, li * 32 + i, tip);
		}
	}
	if (alarming)
		dv_rgba(cr, theme.urgent, 1);
	else
		dv_darker(cr, theme.fg, 1.55, 1);
	dv_label(cr, font, v, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox + cw, y, 0, DV_RIGHT);
	return h;
}

/* resetCreditsText: Codex's free resets, and when the next one lapses */
static void
resetstext(const Line *l, char *out, size_t size)
{
	gint64 left = l->resetsexpire - nowms();
	char d[32];

	*out = '\0';
	if (l->resets <= 0)
		return;
	if (l->resetsexpire && left > 0) {
		duration(left, d, sizeof d);
		snprintf(out, size, "%d free reset%s \u00b7 next expires in %s", l->resets, l->resets == 1 ? "" : "s", d);
	} else {
		snprintf(out, size, "%d free reset%s", l->resets, l->resets == 1 ? "" : "s");
	}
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
	int engaged = engagedline == li || (cursoron && ((curindex == li && (curkind == H_MARK || curkind == H_STAR ||
	                                                                      curkind == H_LAUNCH)) ||
	                                                 ((curkind == H_USE || curkind == H_AUTO) &&
	                                                  curindex / MAXACCOUNTS == li)));
	int i, a, def = isdefault(l);
	char resets[128];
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

		/* the mark, lit by the keyboard as a drag handle */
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
	if (l->naccounts) {
		/* a block per account: its header, then its windows */
		for (a = 0; a < l->naccounts; a++) {
			Account *c = &l->accounts[a];

			y += 16 + (a > 0 ? 6 : 0);
			y += accounthead(cr, li, a, y, draw);
			for (i = 0; i < c->nlimits; i++) {
				y += i ? 12 : 14;
				y += limitrow(cr, &c->limits[i], c->stale, c->fetched, NULL, 0,
				              ((MAXLINES + li) * MAXACCOUNTS + a) * MAXWINDOWS + i, y, draw);
			}
		}
	} else if (l->nlimits > 0) {
		y += 16;
		for (i = 0; i < l->nlimits; i++) {
			if (i > 0)
				y += 12;
			y += limitrow(cr, &l->limits[i], l->stale, l->fetched, l->note, i == 0, li * MAXWINDOWS + i, y, draw);
		}
	}
	/* a balance, or else the spend, under any limits */
	if (l->hasbalance || (l->hasspend && (l->cap > 0 || l->ndays > 0))) {
		y += l->nlimits > 0 || l->naccounts ? 12 : 16;
		y += l->hasbalance ? balancerow(cr, l, y, draw) : spendrow(cr, l, li, y, draw);
	}
	resetstext(l, resets, sizeof resets);
	if (*resets) {
		y += 12;
		if (draw) {
			dv_darker(cr, theme.fg, 1.55, 1);
			dv_label(cr, font, resets, DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y, cw, DV_LEFT);
		}
		y += dv_textheight(cr, font, DV_CAPTION);
	}
	return y - y0;
}

/* Gigabytes from the catalogs' GiB, for a download; memory is counted in
 * GiB, as it's sold (16 GB). */
static double
gb(double gib)
{
	return gib * 1.073741824;
}

/* What a model's line says it's doing: a word, in the accent while it's on
 * its way or running and the urgent colour when it failed, then the rest. */
static void
modelstate(const Model *m, char *word, size_t wsize, char *rest, size_t rsize, const double **colour)
{
	const char *ph = shown(m);

	*rest = '\0';
	*colour = theme.accent;
	if (!strcmp(ph, "running")) {
		snprintf(word, wsize, "Running");
		if (m->remote)
			snprintf(rest, rsize, "%s", m->detail);
		else if (m->memory > 0)
			snprintf(rest, rsize, "about %.0f GB of memory", m->memory);
	} else if (!strcmp(ph, "loading")) {
		snprintf(word, wsize, "Loading\u2026");
	} else if (!strcmp(ph, "starting")) {
		snprintf(word, wsize, "Starting\u2026");
	} else if (!strcmp(ph, "asking")) {
		snprintf(word, wsize, "Starting");
		snprintf(rest, rsize, "%s", m->detail);
	} else if (!strcmp(ph, "setup")) {
		snprintf(word, wsize, "Setting up");
		snprintf(rest, rsize, "%s", m->detail);
	} else if (!strcmp(ph, "reconnecting")) {
		snprintf(word, wsize, "Reconnecting\u2026");
	} else if (!strcmp(ph, "failed")) {
		snprintf(word, wsize, "Failed");
		snprintf(rest, rsize, "%s", m->detail);
		*colour = theme.urgent;
	} else {
		*colour = NULL;
		if (!strcmp(ph, "stopping") || !strcmp(ph, "releasing"))
			snprintf(word, wsize, m->remote ? "Releasing the machine\u2026" : "Stopping\u2026");
		else if (!strcmp(ph, "removing"))
			snprintf(word, wsize, "Removing\u2026");
		else if (!strcmp(ph, "forgetting"))
			snprintf(word, wsize, "Forgetting\u2026");
		else {
			snprintf(word, wsize, "Stopped");
			if (m->remote)
				snprintf(rest, rsize, "costs nothing until started");
			else if (m->memory > 0)
				snprintf(rest, rsize, "takes about %.0f GB of memory", m->memory);
		}
	}
}

/* ModelSection: a separator, the head (mark, name, where it runs, and the
 * buttons: start or stop, the star, the terminal), then what it's doing
 * (a meter while it downloads) with Remove, or Forget for Colab's, which
 * asks again before it acts. */
static double
modelsection(cairo_t *cr, int k, double y0, int draw)
{
	int mi = mlines[k];
	Model *m = &models[mi];
	double y = y0, nameh = dv_textheight(cr, font, DV_BODY), headh = fmax(DV_HEADING, nameh);
	double ab = dv_iconbuttonsize(DV_TITLE), bx = ox + cw, namex = ox + DV_HEADING + 10, textend, x, w, h;
	double capth = dv_textheight(cr, font, DV_CAPTION), by, right;
	int engaged = engagedline == MAXLINES + k ||
	              (cursoron && curindex == mi && (curkind == H_MPLAY || curkind == H_MSTAR || curkind == H_MLAUNCH ||
	                                              curkind == H_MREMOVE || curkind == H_MMARK || curkind == H_MCOLAB));
	int def = modeldefault(m), up = modelup(m), down = !strcmp(shown(m), "downloading");
	char tip[192], where[32], word[64], rest[300], full[400];
	const double *colour;
	DvRect r;

	if (draw)
		dv_separator(cr, &theme, ox, y, cw);
	y += 1 + 16;
	if (draw) {
		/* from the right: the terminal and the star, as a subscription's,
		 * then start or stop, each keeping its place while hidden */
		if (hasopencode && !m->speech) {
			bx -= ab;
			r = (DvRect){ bx, round(y + (headh - ab) / 2), ab, ab };
			dv_iconbutton(cr, &theme, font, r, GL_LAUNCH, DV_TITLE,
			              DV_OUTLINED | (lit(H_MLAUNCH, mi) || (engaged && dv_in(r, px, py)) ? DV_HOT : 0));
			snprintf(tip, sizeof tip, up ? "Open OpenCode on %s" : "Start %s and open OpenCode on it", m->title);
			addhit(r, H_MLAUNCH, mi, tip);
			bx -= 6 + ab;
			r = (DvRect){ bx, round(y + (headh - ab) / 2), ab, ab };
			if (def || engaged) {
				int hot = lit(H_MSTAR, mi) || dv_in(r, px, py);

				if (def) {
					if (hot)
						dv_box(cr, r, DV_RADIUS, theme.accent, 0, DV_LINEHOT);
					dv_rgba(cr, theme.accent, 1);
					dv_label(cr, font, GL_STAR, DV_TITLE, PANGO_WEIGHT_NORMAL, round(r.x + r.w / 2),
					         round(r.y + (r.h - dv_textheight(cr, font, DV_TITLE)) / 2), 0, DV_CENTER);
				} else {
					dv_iconbutton(cr, &theme, font, r, GL_NOSTAR, DV_TITLE, DV_OUTLINED | (hot ? DV_HOT : 0));
				}
				snprintf(tip, sizeof tip, def ? "Default agent: OpenCode on %s" : "Make OpenCode on %s the default agent",
				         m->title);
				addhit(r, H_MSTAR, mi, tip);
			}
			bx -= 6;
		}
		bx -= ab;
		r = (DvRect){ bx, round(y + (headh - ab) / 2), ab, ab };
		if (!modelpassing(m)) {
			dv_iconbutton(cr, &theme, font, r, up ? GL_STOP : GL_PLAY, DV_TITLE,
			              DV_OUTLINED | (lit(H_MPLAY, mi) || (engaged && dv_in(r, px, py)) ? DV_HOT : 0));
			if (m->remote)
				snprintf(tip, sizeof tip, up ? "Stop it and release the Colab machine"
				                             : "Start it on a Colab %s, which costs compute units while it runs",
				         colabgpu(m));
			else
				snprintf(tip, sizeof tip, up ? "Stop it, freeing its memory" : m->here ? "Start it"
				                                                                    : "Download it again, then start it");
			addhit(r, H_MPLAY, mi, tip);
		}
		if (m->remote) {
			bx -= 6 + ab;
			r = (DvRect){ bx, round(y + (headh - ab) / 2), ab, ab };
			dv_iconbutton(cr, &theme, font, r, GL_COLAB, DV_TITLE,
			              DV_OUTLINED | (lit(H_MCOLAB, mi) || (engaged && dv_in(r, px, py)) ? DV_HOT : 0));
			addhit(r, H_MCOLAB, mi, "Choose its GPU and models in the Colab panel");
		}
		textend = bx - 8;

		r = (DvRect){ ox, y + (headh - DV_HEADING) / 2, DV_HEADING, DV_HEADING };
		if (lit(H_MMARK, mi))
			dv_surface(cr, (DvRect){ r.x - 5, r.y - 5, r.w + 10, r.h + 10 }, theme.fg, DV_HOT);
		if (!modelmark[m->remote])
			modelmark[m->remote] = loadmark(m->remote ? "colab" : "local");
		if (modelmark[m->remote]) {
			cairo_set_source_surface(cr, modelmark[m->remote], r.x, r.y);
			cairo_paint(cr);
		}
		addhit(r, H_MMARK, mi, NULL);

		dv_rgba(cr, theme.fg, 1);
		x = namex + dv_label(cr, font, m->title, DV_BODY, PANGO_WEIGHT_BOLD, namex, y + (headh - nameh) / 2,
		                     fmax(0, textend - namex), DV_LEFT);
		if (m->remote)
			snprintf(where, sizeof where, "Colab %s", colabgpu(m));
		else
			snprintf(where, sizeof where, "This Mac");
		if (x + 8 < textend) {
			by = y + (headh - nameh) / 2 + textbaseline(cr, DV_BODY, PANGO_WEIGHT_BOLD) -
			     textbaseline(cr, DV_CAPTION, PANGO_WEIGHT_NORMAL);
			dv_darker(cr, theme.fg, 1.55, 1);
			dv_label(cr, font, where, DV_CAPTION, PANGO_WEIGHT_NORMAL, x + 8, by, textend - x - 8, DV_LEFT);
		}
	}
	y += headh + 14;

	h = dv_textheight(cr, font, DV_BODYSMALL);
	if (draw) {
		const char *link = down ? "Cancel" : m->remote ? "Forget" : "Remove";

		by = y + textbaseline(cr, DV_BODYSMALL, PANGO_WEIGHT_NORMAL) - textbaseline(cr, DV_CAPTION, PANGO_WEIGHT_NORMAL);
		right = ox + cw;
		if (strcmp(shown(m), "removing") && strcmp(shown(m), "forgetting")) {
			if (armed == mi) {
				char ask[64];

				if (down)
					snprintf(ask, sizeof ask, "Cancel the download?");
				else if (m->remote)
					snprintf(ask, sizeof ask, up ? "Release and forget it?" : "Forget it?");
				else
					snprintf(ask, sizeof ask, "Delete its %.1f GB?", gb(m->gib));
				w = dv_textwidth(cr, font, ask, DV_CAPTION, PANGO_WEIGHT_BOLD);
				dv_rgba(cr, theme.urgent, 1);
				dv_label(cr, font, ask, DV_CAPTION, PANGO_WEIGHT_BOLD, right - w, by, 0, DV_LEFT);
				addhit((DvRect){ right - w - 4, by - 4, w + 8, capth + 8 }, H_MREMOVE, mi, "Click again to confirm");
			} else {
				if (down)
					snprintf(tip, sizeof tip, "Stop the download and delete what came");
				else if (m->remote)
					snprintf(tip, sizeof tip, up ? "Release the machine and forget this model"
					                             : "Take this model off the panel");
				else
					snprintf(tip, sizeof tip, "Delete the download (%.1f GB)", gb(m->gib));
				w = textlink(cr, link, right, by, lit(H_MREMOVE, mi), 0, H_MREMOVE, mi, tip, 1);
			}
			right -= w + 16;
		}
		if (down) {
			/* Downloading, its meter and how far it is */
			double titlew = cw * LABELRATIO, pw;
			char pct[16];

			snprintf(pct, sizeof pct, "%.0f%%", floor(m->progress * 100));
			pw = dv_textwidth(cr, font, "100%", DV_BODYSMALL, PANGO_WEIGHT_NORMAL);
			dv_rgba(cr, theme.fg, 1);
			dv_label(cr, font, "Downloading", DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox, y, titlew, DV_LEFT);
			dv_meter(cr, &theme, ox + titlew, round(y + (h - METERH) / 2), right - pw - 10 - (ox + titlew), METERH,
			         m->progress, 0);
			dv_darker(cr, theme.fg, 1.55, 1);
			dv_label(cr, font, pct, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, right, y, 0, DV_RIGHT);
		} else {
			modelstate(m, word, sizeof word, rest, sizeof rest, &colour);
			if (colour)
				dv_rgba(cr, colour, 1);
			else
				dv_darker(cr, theme.fg, 1.55, 1);
			x = ox + dv_label(cr, font, word, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox, y, right - ox, DV_LEFT);
			if (*rest && x + 20 < right) {
				char tail[320];

				snprintf(tail, sizeof tail, " \u00b7 %s", rest);
				dv_darker(cr, theme.fg, 1.55, 1);
				dv_label(cr, font, tail, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, x, y, right - x, DV_LEFT);
			}
			/* the whole of it in a tooltip, when it doesn't fit */
			snprintf(full, sizeof full, *rest ? "%s \u00b7 %s" : "%s", word, rest);
			if (dv_textwidth(cr, font, full, DV_BODYSMALL, PANGO_WEIGHT_NORMAL) > right - ox)
				addhit((DvRect){ ox, y, right - ox, h }, H_MSTATE, mi, full);
		}
	}
	y += h;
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

/* HeroButton: a 34px square in the dim grey at 12%, the glyph in that grey,
 * both lit in the accent (and a 1px border) while hot. */
static void
herobutton(cairo_t *cr, DvRect r, const char *glyph, int kind, const char *tip)
{
	int hot = lit(kind, 0) || dv_in(r, px, py);
	double gh = dv_textheight(cr, font, DV_HEADING);

	dv_roundrect(cr, r.x, r.y, r.w, r.h, DV_RADIUS);
	dv_darker(cr, theme.fg, 1.55, 0.12);
	cairo_fill(cr);
	if (hot) {
		dv_roundrect(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1, DV_RADIUS - 0.5);
		dv_rgba(cr, theme.accent, 1);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		dv_rgba(cr, theme.accent, 1);
	} else {
		dv_darker(cr, theme.fg, 1.55, 1);
	}
	dv_label(cr, font, glyph, DV_HEADING, PANGO_WEIGHT_NORMAL, round(r.x + r.w / 2), round(r.y + (r.h - gh) / 2), 0,
	         DV_CENTER);
	addhit(r, kind, 0, tip);
}

static int
installed(const char *program)
{
	char *path = g_find_program_in_path(program);

	g_free(path);
	return path != NULL;
}

/* The models' tiles: llama.cpp built here; Colab's is its panel, which
 * says what's missing. */
static int
runok(int i)
{
	char *path;
	int ok;

	if (strcmp(choices[i].id, "local"))
		return 1;
	path = g_build_filename(rootdir, "llama.cpp", "build", "bin", "llama-server", NULL);
	ok = nmodels > 0 && g_file_test(path, G_FILE_TEST_IS_EXECUTABLE);
	g_free(path);
	return ok;
}

static int
choiceok(int i)
{
	if (choices[i].group == G_RUN)
		return runok(i);
	if (choices[i].more >= 0 || !strcmp(choices[i].id, "opencode-other"))
		return 1;
	return strcmp(addchecks[i], "missing") && (*addchecks[i] || installed(choices[i].id));
}

static void
choicetip(int i, char *tip, size_t size)
{
	if (choices[i].group == G_RUN)
		snprintf(tip, size, "%s", !strcmp(choices[i].id, "local")
		                              ? (choiceok(i) ? "Run a model on this Mac" : "llama.cpp isn't built here")
		                              : "Choose a GPU and a model on Colab");
	else if (choices[i].more >= 0 || !strcmp(choices[i].id, "opencode-other"))
		*tip = '\0';
	else if (!choiceok(i))
		snprintf(tip, size, strcmp(choices[i].id, "claude") && strcmp(choices[i].id, "codex") &&
		                    strcmp(choices[i].id, "grok") ? "%s runs in OpenCode, which isn't installed"
		                                                   : "%s isn't installed", choices[i].name);
	else if (!strcmp(addchecks[i], "additional"))
		snprintf(tip, size, "Add another %s account", choices[i].name);
	else
		snprintf(tip, size, "Sign in to %s", choices[i].name);
}

/* AddChoice: a large mark (More's glyph in its square) over its name. */
static double
tile(cairo_t *cr, int i, DvRect r, int draw)
{
	double marks = round(DV_DISPLAY * 1.6), nameh = dv_textheight(cr, font, DV_BODY);
	int ok = choiceok(i), hot = ok && (lit(H_CHOICE, i) || dv_in(r, px, py)), scale = hot;
	char tip[128];
	double top = r.y + 8;

	if (!draw)
		return marks + 10 + nameh + 16;
	cairo_push_group(cr);
	cairo_save(cr);
	cairo_translate(cr, r.x + r.w / 2, top + marks / 2);
	if (scale)
		cairo_scale(cr, 1.08, 1.08);
	if (choices[i].more >= 0 && !choicemarks[i]) {
		dv_rgba(cr, hot ? theme.accent : theme.fg, 1);
		dv_label(cr, font, GL_MORE, (int)marks, PANGO_WEIGHT_NORMAL, 0, -dv_textheight(cr, font, (int)marks) / 2, 0,
		         DV_CENTER);
	} else if (choicemarks[i]) {
		double mw = markwidth(choicemarks[i]);
		double mh = markheight(choicemarks[i]);

		cairo_set_source_surface(cr, choicemarks[i], -mw / 2, -mh / 2);
		cairo_paint(cr);
	}
	cairo_restore(cr);
	dv_rgba(cr, hot ? theme.accent : theme.fg, 1);
	dv_label(cr, font, choices[i].name, DV_BODY, PANGO_WEIGHT_BOLD, round(r.x + r.w / 2), top + marks + 10, r.w,
	         DV_CENTER);
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, ok ? 1 : 0.5);
	choicetip(i, tip, sizeof tip);
	addhit(r, H_CHOICE, i, tip);
	return r.h;
}

/* Pick, in three blocks: a subscription, pay as you go, or a model of your
 * own, four across. */
static double
picksection(cairo_t *cr, double y0, int draw)
{
	static const char *heads[] = { "USE A SUBSCRIPTION", "USE PAY AS YOU GO", "RUN YOUR OWN MODEL" };
	double y = y0, tileh = tile(cr, 0, (DvRect){ 0 }, 0), tilew = (cw - 3 * 10) / 4;
	int g, i, n;

	for (g = G_SUB; g <= G_RUN; g++) {
		if (g > G_SUB) {
			y += 14;
			if (draw)
				dv_separator(cr, &theme, ox, y, cw);
			y += 1 + 10;
		}
		y += dv_header(cr, &theme, font, draw ? heads[g] : NULL, ox, y);
		y += 10;
		for (i = n = 0; i < (int)LENGTH(choices); i++) {
			if (choices[i].group != g)
				continue;
			if (n && n % 4 == 0)
				y += tileh + 10;
			tile(cr, i, (DvRect){ ox + (n % 4) * (tilew + 10), y, tilew, tileh }, draw);
			n++;
		}
		y += tileh;
	}
	return y - y0;
}

/* This Mac's catalog, a row each: the model's name and what it's for, and
 * on the right what it is here (running, downloaded, its size) over the
 * memory it takes. One too large for this machine's memory is dimmed. */
static double
modellist(cairo_t *cr, double y0, int draw)
{
	int i, ok, hot;
	double y = y0, nameh = dv_textheight(cr, font, DV_BODY), capth = dv_textheight(cr, font, DV_CAPTION);
	double rowh = 8 + nameh + 2 + capth + 8, markw = 20, rw, mh;
	char top[64], under[64], tip[192];

	y += dv_header(cr, &theme, font, draw ? "ON THIS MAC" : NULL, ox, y);
	if (!modelsmall)
		modelsmall = loadmarksize("local", (int)markw);
	for (i = 0; i < nmodels; i++) {
		Model *m = &models[i];
		DvRect r = { ox, y + 4, cw, rowh };

		if (m->remote)
			continue;
		y += 4 + rowh;
		if (!draw)
			continue;
		ok = modelfits(m);
		hot = ok && (lit(H_MPICK, i) || dv_in(r, px, py));
		if (modelup(m))
			snprintf(top, sizeof top, "Running");
		else if (!strcmp(shown(m), "downloading"))
			snprintf(top, sizeof top, "Downloading");
		else if (m->here)
			snprintf(top, sizeof top, "Downloaded");
		else
			snprintf(top, sizeof top, "%.1f GB", gb(m->gib));
		if (m->memory > 0)
			snprintf(under, sizeof under, "needs %.0f GB", m->memory);
		else
			*under = '\0';

		cairo_push_group(cr);
		dv_surface(cr, r, theme.fg, hot ? DV_HOT : 0);
		if (modelsmall) {
			mh = markheight(modelsmall);
			cairo_set_source_surface(cr, modelsmall, r.x + 8, round(r.y + (rowh - mh) / 2));
			cairo_paint(cr);
		}
		rw = fmax(dv_textwidth(cr, font, top, DV_CAPTION, PANGO_WEIGHT_NORMAL),
		          dv_textwidth(cr, font, under, DV_CAPTION, PANGO_WEIGHT_NORMAL));
		dv_rgba(cr, hot ? theme.accent : theme.fg, 1);
		dv_label(cr, font, m->title, DV_BODY, PANGO_WEIGHT_BOLD, r.x + 8 + markw + 10, r.y + 8,
		         r.w - (8 + markw + 10) - rw - 16, DV_LEFT);
		dv_darker(cr, theme.fg, 1.55, 1);
		dv_label(cr, font, m->about, DV_CAPTION, PANGO_WEIGHT_NORMAL, r.x + 8 + markw + 10, r.y + 8 + nameh + 2,
		         r.w - (8 + markw + 10) - rw - 16, DV_LEFT);
		if (modelup(m) || m->here)
			dv_rgba(cr, theme.accent, 1);
		dv_label(cr, font, top, DV_CAPTION, PANGO_WEIGHT_NORMAL, r.x + r.w - 8, r.y + 8 + (nameh - capth) / 2, 0,
		         DV_RIGHT);
		if (ok)
			dv_darker(cr, theme.fg, 1.55, 1);
		else
			dv_rgba(cr, theme.urgent, 1);
		dv_label(cr, font, under, DV_CAPTION, PANGO_WEIGHT_NORMAL, r.x + r.w - 8, r.y + 8 + nameh + 2, 0, DV_RIGHT);
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, ok ? 1 : 0.5);
		if (!ok)
			snprintf(tip, sizeof tip, "It needs about %.0f GB of memory; this Mac has %.0f GB", m->memory, memtotal);
		else if (modelup(m))
			snprintf(tip, sizeof tip, "It runs here now");
		else if (m->here)
			snprintf(tip, sizeof tip, "Make it the default and start it");
		else
			snprintf(tip, sizeof tip, "Download %.1f GB, then start it", gb(m->gib));
		addhit(r, H_MPICK, i, tip);
	}
	y += 12;
	dv_darker(cr, theme.fg, 1.55, 1);
	y += wrapped(cr, "Models here run on the processor. Starting one stops the one running, here or on Colab.",
	             DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y, cw, draw);
	return y - y0;
}

/* More: the providers behind a More tile, a row each, then for pay as you
 * go OpenCode's own sign-in for the rest; or a catalog of models. */
static double
moresection(cairo_t *cr, double y0, int draw)
{
	double y = y0, rowh = 36, markw = 20, nameh = dv_textheight(cr, font, DV_BODY);
	int i;

	if (addmore == G_MORELOCAL)
		return modellist(cr, y0, draw);

	y += dv_header(cr, &theme, font, draw ? (addmore == G_MORESUB ? "USE A SUBSCRIPTION" : "USE PAY AS YOU GO") : NULL,
	               ox, y);
	for (i = 0; i < (int)LENGTH(choices); i++) {
		DvRect r = { ox, y + 4, cw, rowh };
		int other = !strcmp(choices[i].id, "opencode-other"), ok, hot;
		char tip[128];

		if (choices[i].group != addmore)
			continue;
		y += 4 + rowh;
		if (!draw)
			continue;
		ok = choiceok(i);
		hot = ok && (lit(H_CHOICE, i) || dv_in(r, px, py));
		cairo_push_group(cr);
		dv_surface(cr, r, theme.fg, hot ? DV_HOT : 0);
		if (!other && choicesmall[i]) {
			double mh = markheight(choicesmall[i]);

			cairo_set_source_surface(cr, choicesmall[i], r.x + 8, round(r.y + (rowh - mh) / 2));
			cairo_paint(cr);
		}
		dv_rgba(cr, hot ? theme.accent : theme.fg, 1);
		dv_label(cr, font, choices[i].name, DV_BODY, other ? PANGO_WEIGHT_NORMAL : PANGO_WEIGHT_BOLD,
		         r.x + 8 + markw + 10, r.y + (rowh - nameh) / 2, r.w - (8 + markw + 10) - 8, DV_LEFT);
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, ok ? 1 : 0.5);
		choicetip(i, tip, sizeof tip);
		addhit(r, H_CHOICE, i, tip);
	}
	return y - y0;
}

/* A text field with its confirm button inside its right end: the name, or the code. */
static double
fieldrow(cairo_t *cr, double y, const char *placeholder, int masked, int draw)
{
	double fh = dv_fieldheight(cr, font, DV_PADY), b = dv_iconbuttonsize(DV_TITLE), inset = 4;
	DvRect r = { ox, y, cw, fh }, ok = { ox + cw - inset - b, round(y + (fh - b) / 2), b, b };

	if (!draw)
		return fh;
	dv_fieldpad(cr, &theme, font, r, DV_GAP, b + 2 * inset, addfield, placeholder, masked, DV_FOCUS);
	if (*addfield) {
		dv_iconbutton(cr, &theme, font, ok, GL_CHECK, DV_TITLE,
		              lit(H_FIELDOK, 0) || dv_in(ok, px, py) ? DV_HOT : 0);
		addhit(ok, H_FIELDOK, 0, "Confirm");
	}
	return fh;
}

/* A TextLink on its own line, from the left. */
static double
linkrow(cairo_t *cr, const char *text, int kind, double y, int draw)
{
	double w = dv_textwidth(cr, font, text, DV_CAPTION, PANGO_WEIGHT_NORMAL);

	textlink(cr, text, ox + w, y, lit(kind, 0), 0, kind, 0, NULL, draw);
	return dv_textheight(cr, font, DV_CAPTION);
}

static int
pastelinkshown(void)
{
	return addchoice >= 0 && !strcmp(choices[addchoice].id, "claude") && !addneedspaste && !addchecking;
}

/* What's being set up, after the separator: naming it, the sign-in as the
 * CLI tells it (a code to confirm, a field for one to paste back, the page
 * to open again), or why it failed. */
static double
addsection(cairo_t *cr, double y0, int draw)
{
	double y = y0;

	if (draw)
		dv_separator(cr, &theme, ox, y, cw);
	y += 1 + 14;
	switch (addstage) {
	case ADD_PICK:
		y += picksection(cr, y, draw);
		break;
	case ADD_MORE:
		y += moresection(cr, y, draw);
		break;
	case ADD_NAME:
		dv_darker(cr, theme.fg, 1.55, 1);
		y += wrapped(cr, "Name this account. It signs in through a private window, so your browser's current "
		             "account isn't picked up.", DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y, cw, draw);
		y += 10;
		y += fieldrow(cr, y, "Work", 0, draw);
		break;
	case ADD_RUNNING:
		if (!addphase) {
			dv_darker(cr, theme.fg, 1.55, 1);
			y += wrapped(cr, addstatus, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox, y, cw, draw);
			break;
		}
		dv_rgba(cr, theme.fg, 1);
		y += wrapped(cr, addkeyentry ? (addneedspaste ? "Paste your API key" : "Checking the key\u2026")
		                 : addchecking ? "Checking the code\u2026" : "Log in through your browser",
		             DV_BODY, PANGO_WEIGHT_BOLD, ox, y, cw, draw);
		/* only what the plain line doesn't say: which window, when private */
		if (addprivate && !addchecking) {
			y += 10;
			dv_darker(cr, theme.fg, 1.55, 1);
			y += wrapped(cr, addstatus, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox, y, cw, draw);
		}
		if (*addcode) {
			PangoLayout *l;
			PangoAttrList *attrs;

			y += 10;
			dv_darker(cr, theme.fg, 1.55, 1);
			y += wrapped(cr, "Confirm this code in your browser", DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y, cw, draw);
			y += 4;
			l = dv_text(cr, font, addcode, DV_DISPLAY, PANGO_WEIGHT_BOLD);
			attrs = pango_attr_list_new();
			pango_attr_list_insert(attrs, pango_attr_letter_spacing_new(2 * PANGO_SCALE));
			pango_layout_set_attributes(l, attrs);
			pango_attr_list_unref(attrs);
			if (draw) {
				dv_rgba(cr, theme.accent, 1);
				cairo_move_to(cr, ox, y);
				pango_cairo_show_layout(cr, l);
			}
			g_object_unref(l);
			y += dv_textheight(cr, font, DV_DISPLAY);
		}
		if (addneedspaste) {
			y += 10;
			dv_darker(cr, theme.fg, 1.55, 1);
			y += wrapped(cr, *pastehint ? pastehint : "If the page shows a code instead of finishing, paste it here.",
			             DV_CAPTION, PANGO_WEIGHT_NORMAL, ox, y, cw, draw);
			y += 6;
			y += fieldrow(cr, y, addkeyentry ? "API key" : "Code", 1, draw);
		}
		if (pastelinkshown()) {
			y += 10;
			y += linkrow(cr, "Page showing a code instead?", H_PASTELINK, y, draw);
		}
		if (*addurl && !addchecking) {
			y += 10;
			y += linkrow(cr, "Open the sign-in page again", H_REOPEN, y, draw);
		}
		break;
	case ADD_ERROR:
		dv_rgba(cr, theme.urgent, 1);
		y += wrapped(cr, addresult, DV_BODYSMALL, PANGO_WEIGHT_NORMAL, ox, y, cw, draw);
		break;
	}
	return y - y0;
}

static double
layout(cairo_t *cr, int draw)
{
	double y = oy, bw = 34, heroh, trailw = adding ? bw : 2 * bw + 6;
	int setup = adding && addstage != ADD_PICK && addstage != ADD_MORE && addchoice >= 0;
	const char *meta = setup ? "Setting up" : adding ? "Subscriptions, keys and models"
	                   : nphrases ? phrases[phrase % nphrases] : "Let's make something cool";
	char tip[96];
	int i;

	nhits = 0;
	heroh = dv_hero(cr, &theme, font, ox, y, cw, setup ? "" : GL_AGENTS, theme.fg, 1,
	                setup ? choices[addchoice].name : adding ? "Add an agent" : "Agents", meta, NULL, adding ? 1 : metaalpha, trailw, bw, draw);
	if (draw && setup && setupmark) {
		double mh = markheight(setupmark);

		cairo_set_source_surface(cr, setupmark, ox, round(y + (heroh - mh) / 2));
		cairo_paint(cr);
	}
	if (draw) {
		/* the + (the X that leaves the add screen), then the default agent */
		DvRect r = { ox + cw - bw, round(y + (heroh - bw) / 2), bw, bw };

		if (!adding) {
			int dm = g_str_has_prefix(defaultagent, "model:") ? findmodel(defaultagent + 6) : -1;

			if (dm >= 0)
				snprintf(tip, sizeof tip, "Start OpenCode on %s", models[dm].title);
			else
				snprintf(tip, sizeof tip, *defaultagent ? "Start %s" : "Start an agent", defaultagent);
			herobutton(cr, r, GL_LAUNCH, H_HEROLAUNCH, tip);
			r.x -= bw + 6;
		}
		herobutton(cr, r, adding ? GL_CLOSE : GL_ADD, H_ADD, adding ? "Back to the limits" : "Add an agent or a model");
	}
	y += heroh;
	if (adding)
		return y + 16 + addsection(cr, y + 16, draw) - oy;
	for (i = 0; i < nlines; i++)
		y += 16 + section(cr, i, y + 16, draw);
	for (i = 0; i < nmlines; i++)
		y += 16 + modelsection(cr, i, y + 16, draw);
	if (starters_shown())
		y += 16 + startersection(cr, y + 16, draw);
	return y - oy;
}

/* --------------------------------------------------------------- drawing */

/* Text broken into lines at spaces, each fitting w, for a tooltip. */
static void
wraptip(cairo_t *cr, const char *text, double w, char *out, size_t size)
{
	char **words = g_strsplit(text, " ", -1);
	GString *g = g_string_new(""), *line = g_string_new("");
	int i;

	for (i = 0; words[i]; i++) {
		char *next = g_strdup_printf("%s%s%s", line->str, line->len ? " " : "", words[i]);

		if (line->len && dv_textwidth(cr, font, next, DV_BODYSMALL, PANGO_WEIGHT_NORMAL) > w) {
			g_string_append_printf(g, "%s%s", g->len ? "\n" : "", line->str);
			g_string_assign(line, words[i]);
		} else {
			g_string_assign(line, next);
		}
		g_free(next);
	}
	if (line->len)
		g_string_append_printf(g, "%s%s", g->len ? "\n" : "", line->str);
	snprintf(out, size, "%s", g->str);
	g_string_free(g, TRUE);
	g_string_free(line, TRUE);
	g_strfreev(words);
}

/* The tooltip of what the pointer rests on, below it or else above, in
 * lines that fit the card when it's longer. */
static void
tooltip(cairo_t *cr)
{
	Hit *h;
	double y, fit = width - 8 - 2 * DV_PADX - 2;
	char tip[1024];

	if (tiphit < 0 || tiphit >= nhits || !*hits[tiphit].tip || !dv_in(hits[tiphit].r, px, py))
		return;
	h = &hits[tiphit];
	snprintf(tip, sizeof tip, "%s", h->tip);
	if (!strchr(tip, '\n') && dv_textwidth(cr, font, tip, DV_BODYSMALL, PANGO_WEIGHT_NORMAL) > fit)
		wraptip(cr, h->tip, fit, tip, sizeof tip);
	y = h->r.y + h->r.h + 4;
	if (y + dv_tooltipheight(cr, font, tip) > winh - 4)
		y = h->r.y - 4 - dv_tooltipheight(cr, font, tip);
	dv_tooltip(cr, &theme, font, tip, h->r.x + h->r.w / 2, y, 4, width - 4);
}

static void
resize(void)
{
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = context(tmp);
	int h = (int)ceil(layout(cr, 0)) + 2 * (DV_POPUPPAD + DV_POPUPBORDER);
	int maxh = fmin(maxheight + 2 * (DV_POPUPPAD + DV_POPUPBORDER),
	                (wl ? outh : dv_pixels(DisplayHeight(dpy, screen), 1 / xk)) - winy - edge);

	cairo_destroy(cr);
	cairo_surface_destroy(tmp);
	if (h > maxh)
		h = maxh;
	if (h != winh) {
		winh = h;
		if (!wl) {
			XResizeWindow(dpy, win, dv_pixels(width, xk), dv_pixels(winh, xk));
			dv_xresize(surface, width, winh);
		}
	}
}

static gboolean redrawnow(gpointer data);
static void wregion(void);

static void
draw(void)
{
	cairo_t *cr;

	/* a fading phrase doesn't change the card's height */
	if (!fadeid)
		resize();
	if (wl && !(surface = dv_wbufferpart(wsurf, winx, winy, width, winh))) {
		if (!redrawid) /* both buffers on screen: soon */
			redrawid = g_timeout_add(8, redrawnow, NULL);
		return;
	}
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
	if (wl) {
		dv_wpresent(wsurf);
		wregion();
	} else {
		XFlush(dpy);
	}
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

static void stopsignin(void);
static void checkadd(void);
static void setadding(int on);

static void
quit(void)
{
	/* a sign-in running ends with the panel, as Cancel ends it */
	stopsignin();
	if (wl) {
		dv_wdestroy(wsurf);
		dv_wroundtrip(wl);
		exit(0);
	}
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
		fprintf(stderr, "sxn-agents: %s\n", err->message);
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
	char *path = g_build_filename(exedir, "sxn-agent-usage", NULL);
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
	char *argv[] = { "sxn-agent", lines[li].keyprovider ? "provider" : "open",
	                 lines[li].keyprovider ? lines[li].id : (char *)h, NULL };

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
	char *argv[] = { "sxn-agent", "default", (char *)h, NULL };

	if (!h || isdefault(&lines[li]))
		return;
	spawn(argv);
	snprintf(defaultagent, sizeof defaultagent, "%s", h);
	redraw();
}

static void
startprompt(int i)
{
	char *argv[] = { "sxn-agent", "make", (char *)starters[i].make, NULL };

	spawn(argv);
	quit();
}

/* Use: new sessions (and, for Claude, running ones) move to this account.
 * The records follow once sxn-agent-account's update lands. */
static void
useaccount(int id)
{
	Line *l = &lines[id / MAXACCOUNTS];
	Account *a = &l->accounts[id % MAXACCOUNTS];
	char *argv[] = { "sxn-agent-account", "use", l->id, a->id, NULL };
	int i;

	if (a->active)
		return;
	spawn(argv);
	for (i = 0; i < l->naccounts; i++)
		l->accounts[i].active = &l->accounts[i] == a;
	if (curkind == H_USE || curkind == H_AUTO)
		cursoron = 0;
	redraw();
}

/* Autoswitch: at the threshold, switch by itself instead of offering it. */
static void
toggleauto(Line *l)
{
	char *argv[] = { "sxn-agent-account", "mode", l->id, l->autoswitch ? "manual" : "auto", NULL };

	spawn(argv);
	l->autoswitch = !l->autoswitch;
	redraw();
}

/* sxn-models, in a session of its own: a download or a Colab machine's
 * setup goes on after the panel closes. */
static void
models_do(const char *a, const char *b, const char *c)
{
	char *argv[] = { "setsid", "-f", "sxn-models", (char *)a, (char *)b, (char *)c, NULL };

	spawn(argv);
}

static gboolean
pendover(gpointer data)
{
	readmodels();
	redraw();
	return G_SOURCE_REMOVE;
}

/* What was clicked shows at once, until the runtime folder answers. */
static void
setpend(Model *m, const char *what)
{
	snprintf(m->pend, sizeof m->pend, "%s", what);
	snprintf(m->pendfrom, sizeof m->pendfrom, "%s", m->phase);
	m->pendat = g_get_monotonic_time();
	g_timeout_add(10100, pendover, NULL);
	readmodels();
	redraw();
}

/* Start or stop: a model here starts in place of whatever runs (a missing
 * one downloads first); one on Colab gets a machine, or gives it back. */
static void
modelplay(int mi)
{
	Model *m = &models[mi];

	if (modelpassing(m))
		return;
	if (modelup(m)) {
		models_do(m->remote ? "remote" : "stop", m->remote ? "stop" : NULL, NULL);
		setpend(m, "stopping");
	} else if (m->remote) {
		models_do("remote", "start", m->name);
		setpend(m, "starting");
	} else {
		models_do(m->here ? "start" : "use", m->name, NULL);
		setpend(m, m->here ? "starting" : "downloading");
	}
}

/* A row of this Mac's catalog: the model starts (downloading first, if it
 * must), and the panel goes back to the lines to show it. */
static void
pickmodel(int mi)
{
	Model *m = &models[mi];

	if (!modelfits(m))
		return;
	setadding(0);
	if (!modelup(m) && !modelpassing(m)) {
		models_do("use", m->name, NULL);
		setpend(m, m->here ? "starting" : "downloading");
	}
}

static void
modellaunch(int mi)
{
	char id[64], *argv[] = { "sxn-agent", "model", id, NULL };

	if (!hasopencode || models[mi].speech)
		return;
	modelid(&models[mi], id, sizeof id);
	spawn(argv);
	quit();
}

/* The Colab panel, from the same place on the bar (sxn-panel closes this
 * one as it opens it; this one goes first, letting go of the keyboard). */
static void
opencolab(void)
{
	char x[16], *argv[] = { "sxn-panel", "colab", x, NULL };

	snprintf(x, sizeof x, "%d", wl ? anchor : (int)lround(anchor * xk));
	spawn(argv);
	quit();
}

static void
modelstar(int mi)
{
	char agent[64], id[56], *argv[] = { "sxn-agent", "default", agent, NULL };

	if (!hasopencode || models[mi].speech || modeldefault(&models[mi]))
		return;
	modelid(&models[mi], id, sizeof id);
	snprintf(agent, sizeof agent, "model:%s", id);
	spawn(argv);
	snprintf(defaultagent, sizeof defaultagent, "%s", agent);
	redraw();
}

static gboolean
disarm(gpointer data)
{
	armid = 0;
	armed = -1;
	redraw();
	return G_SOURCE_REMOVE;
}

/* Remove (Forget, Cancel) asks again first, for 4 s. */
static void
modelremove(int mi)
{
	Model *m = &models[mi];

	if (armed != mi) {
		armed = mi;
		if (armid)
			g_source_remove(armid);
		armid = g_timeout_add(4000, disarm, NULL);
		redraw();
		return;
	}
	if (armid)
		g_source_remove(armid), armid = 0;
	armed = -1;
	if (m->remote) {
		models_do("remote", "forget", NULL);
		setpend(m, "forgetting");
	} else {
		models_do("remove", m->name, NULL);
		setpend(m, "removing");
	}
}

static const long grabmask = ButtonPressMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask;

/* While a sign-in runs, the keyboard is the panel's only while the pointer
 * is over it, so a code can be pasted here and the browser used beside. */
static void
holdkeys(int on)
{
	if (wl) {
		/* the card alone takes input meanwhile (wregion), the keyboard
		 * only while the pointer is over it */
		if (on != kbdheld) {
			dv_wkeyboard(wsurf, on ? DV_WKEYEXCLUSIVE : DV_WKEYNONE);
			dv_wcommit(wsurf);
			kbdheld = on;
		}
		return;
	}
	if (on && !kbdheld)
		kbdheld = XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
	else if (!on && kbdheld) {
		XUngrabKeyboard(dpy, CurrentTime);
		kbdheld = 0;
	}
	XFlush(dpy);
}

static int
signingin(void)
{
	return adding && addstage == ADD_RUNNING;
}

/* While a sign-in runs under Wayland the card alone takes input, its
 * rectangle followed as it changes size. */
static void
wregion(void)
{
	int r[4] = { winx, winy, width, winh };

	if (!wl || !signingin() || !memcmp(r, regionset, sizeof r))
		return;
	memcpy(regionset, r, sizeof r);
	dv_wregion(wsurf, r, 1);
	dv_wcommit(wsurf);
}

/* Back to holding both, as the panel does the rest of the time. */
static void
regrab(void)
{
	kbdheld = 0;
	if (wl) {
		memset(regionset, 0, sizeof regionset);
		dv_wpanelhold(wsurf, 1);
		return;
	}
	dv_xgrab(dpy, win, grabmask, None);
}

/* A sign-in that's running stops (its CLI and any half-made home with it). */
static void
stopsignin(void)
{
	if (addproc) {
		g_subprocess_send_signal(addproc, SIGTERM);
		g_clear_object(&addproc);
	}
}

static void
setadding(int on)
{
	int i, was = signingin();

	stopsignin();
	if (on)
		checkadd();
	adding = on;
	addstage = ADD_PICK;
	addchoice = -1;
	*addfield = '\0';
	if (was)
		regrab();
	addmore = -1;
	for (i = 0; on && i < (int)LENGTH(choices); i++) {
		if ((choices[i].more >= 0 && choices[i].group != G_RUN) || !strcmp(choices[i].id, "opencode-other"))
			continue;
		if (!choicemarks[i])
			choicemarks[i] = loadmarksize(choices[i].id, (int)round(DV_DISPLAY * 1.6));
		if (!choicesmall[i])
			choicesmall[i] = loadmarksize(choices[i].id, 20);
	}
	cursoron = 0;
	curkind = curindex = -1;
	tiphit = -1;
	redraw();
}

static void
readchecks(const char *out)
{
	char **lines = g_strsplit(out ? out : "", "\n", -1), **l;
	int i;

	for (l = lines; *l; l++) {
		char **f = g_strsplit(*l, " ", 2);

		for (i = 0; f[0] && f[1] && i < (int)LENGTH(choices); i++)
			if (!strcmp(f[0], choices[i].id))
				snprintf(addchecks[i], sizeof addchecks[i], "%s", g_strstrip(f[1]));
		g_strfreev(f);
	}
	g_strfreev(lines);
}

static void
checked(GObject *source, GAsyncResult *res, gpointer data)
{
	char *out = NULL;

	if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), res, &out, NULL, NULL))
		readchecks(out);
	g_free(out);
	g_object_unref(source);
	redraw();
}

/* Whether each would be a first sign-in or another account (named first). */
static void
checkadd(void)
{
	GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL,
	                                  "sxn-agent-account", "add", "--check", NULL);
	int i;

	for (i = 0; i < (int)LENGTH(choices); i++)
		*addchecks[i] = '\0';
	if (p)
		g_subprocess_communicate_utf8_async(p, NULL, NULL, checked, NULL);
}

/* One line from the sign-in: the add command's own are tagged; everything
 * else is the CLI talking, where only the link, a code to confirm and an
 * invitation to paste one back matter (handleAddLine). */
static void
signinline(char *line)
{
	GRegex *ansi = g_regex_new("\x1b\\[[0-9;]*m", 0, 0, NULL);
	char *text = g_regex_replace(ansi, line, -1, 0, "", 0, NULL);
	GMatchInfo *m = NULL;
	GRegex *code = g_regex_new("(?:^|code:)\\s*([A-Z0-9]{4}-[A-Z0-9]{4})\\s*$", 0, 0, NULL);
	GRegex *url = g_regex_new("(https://\\S+)", 0, 0, NULL);

	if (g_str_has_prefix(text, "@@scionux key ")) {
		/* an API key is the sign-in: the field takes it, under what it's for */
		snprintf(pastehint, sizeof pastehint, "%s", text + 12);
		addneedspaste = addkeyentry = addphase = 1;
		addchecking = 0;
	} else if (g_str_has_prefix(text, "@@scionux status ")) {
		snprintf(addstatus, sizeof addstatus, "%s", text + 15);
		addphase = 1;
	} else if (g_str_has_prefix(text, "@@scionux done ")) {
		/* back to the page, where the account shows once its limits arrive;
		 * the command finishes on its own (its notification is still to go) */
		g_clear_object(&addproc);
		setadding(0);
	} else if (g_str_has_prefix(text, "@@scionux error ")) {
		snprintf(addresult, sizeof addresult, "%s", text + 14);
		addstage = ADD_ERROR;
		addchecking = 0;
		g_clear_object(&addproc);
		regrab();
	} else {
		if (g_regex_match(code, text, 0, &m)) {
			char *c = g_match_info_fetch(m, 1);

			snprintf(addcode, sizeof addcode, "%s", c);
			g_free(c);
		}
		g_match_info_free(m);
		m = NULL;
		if (!addchecking && g_regex_match_simple("paste code", text, G_REGEX_CASELESS, 0))
			addneedspaste = 1;
		if (!*addurl && g_regex_match(url, text, 0, &m)) {
			char *u = g_match_info_fetch(m, 1);

			snprintf(addurl, sizeof addurl, "%s", u);
			g_free(u);
		}
		g_match_info_free(m);
	}
	g_regex_unref(ansi);
	g_regex_unref(code);
	g_regex_unref(url);
	g_free(text);
	redraw();
}

/* Lines until the output ends; an end before done or error is a sign-in
 * that didn't finish. data is the process the stream belongs to. */
static void
gotline(GObject *source, GAsyncResult *res, gpointer data)
{
	GDataInputStream *in = G_DATA_INPUT_STREAM(source);
	GSubprocess *proc = data;
	char *line = g_data_input_stream_read_line_finish(in, res, NULL, NULL);

	if (!line) {
		if (proc == addproc && signingin()) {
			snprintf(addresult, sizeof addresult, "The sign-in didn't finish.");
			addstage = ADD_ERROR;
			addchecking = 0;
			g_clear_object(&addproc);
			regrab();
			redraw();
		}
		g_object_unref(in);
		g_object_unref(proc);
		return;
	}
	if (proc == addproc)
		signinline(line);
	g_free(line);
	g_data_input_stream_read_line_async(in, G_PRIORITY_DEFAULT, NULL, gotline, proc);
}

/* sxn-agent-account add --events, its output followed line by line; the
 * pointer is let go so the browser it opens can be used. */
static void
startadd(const char *name)
{
	char label[sizeof addfield];
	const char *argv[] = { "sxn-agent-account", "add", "--events", choices[addchoice].id, label, NULL };
	GError *err = NULL;
	GDataInputStream *in;

	/* the name may be the field itself, emptied below */
	snprintf(label, sizeof label, "%s", name ? name : "");
	if (!*label)
		argv[4] = NULL;
	addprivate = !strcmp(addchecks[addchoice], "additional");
	snprintf(addstatus, sizeof addstatus, "Starting\u2026");
	*addcode = *addurl = *addresult = *addfield = '\0';
	addphase = addneedspaste = addchecking = addkeyentry = 0;
	*pastehint = '\0';
	addproc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
	                                  G_SUBPROCESS_FLAGS_STDERR_MERGE, &err);
	if (!addproc) {
		snprintf(addresult, sizeof addresult, "%s", err->message);
		g_error_free(err);
		addstage = ADD_ERROR;
		redraw();
		return;
	}
	in = g_data_input_stream_new(g_subprocess_get_stdout_pipe(addproc));
	g_data_input_stream_read_line_async(in, G_PRIORITY_DEFAULT, NULL, gotline, g_object_ref(addproc));
	addstage = ADD_RUNNING;
	cursoron = 0;
	curkind = curindex = -1;
	if (wl) {
		/* the card alone takes the pointer: the browser can be used
		 * beside it */
		dv_wkeyboard(wsurf, DV_WKEYNONE);
		wregion();
	} else {
		XUngrabPointer(dpy, CurrentTime);
		XUngrabKeyboard(dpy, CurrentTime);
	}
	kbdheld = 0;
	if (px >= 0)
		holdkeys(1);
	redraw();
}

/* A tile: a second account is named first; a first one signs in at once. */
static void
chooseadd(int i)
{
	char *out = NULL;

	char *other[] = { "sxn-ui", "term", "sxn-agent", "bash", "-c",
	                  "opencode auth login; echo; read -rsn1 -p 'Press any key to close.'", NULL };

	if (choices[i].group == G_RUN && !choiceok(i))
		return;
	if (choices[i].more == G_MORECOLAB) {
		opencolab();
		return;
	}
	/* More opens its list; the rest of OpenCode's providers sign in there */
	if (choices[i].more >= 0) {
		addmore = choices[i].more;
		addstage = ADD_MORE;
		cursoron = 0;
		curkind = curindex = -1;
		redraw();
		return;
	}
	if (!strcmp(choices[i].id, "opencode-other")) {
		spawn(other);
		quit();
		return;
	}
	if (!choiceok(i))
		return;
	/* the check hasn't answered yet: ask again, and wait this once */
	if (!*addchecks[i] && g_spawn_command_line_sync("sxn-agent-account add --check", &out, NULL, NULL, NULL))
		readchecks(out);
	g_free(out);
	addchoice = i;
	if (setupmark)
		cairo_surface_destroy(setupmark);
	setupmark = loadmarksize(choices[i].id, DV_DISPLAY);
	if (!strcmp(addchecks[i], "additional")) {
		addstage = ADD_NAME;
		*addfield = '\0';
		cursoron = 0;
		redraw();
	} else {
		startadd("");
	}
}

/* The code goes to the CLI's stdin, where its prompt waits for it. */
static void
submitpaste(void)
{
	GOutputStream *out;
	char *line;

	g_strstrip(addfield);
	if (!addproc || !*addfield)
		return;
	out = g_subprocess_get_stdin_pipe(addproc);
	line = g_strdup_printf("%s\n", addfield);
	g_output_stream_write_all(out, line, strlen(line), NULL, NULL, NULL);
	g_output_stream_flush(out, NULL, NULL);
	g_free(line);
	memset(addfield, 0, sizeof addfield);
	addneedspaste = 0;
	/* a key's heading says it's being checked; a code's link goes away */
	addchecking = !addkeyentry;
	redraw();
}

static void
submitfield(void)
{
	if (addstage == ADD_NAME) {
		g_strstrip(addfield);
		startadd(addfield);
	} else if (signingin() && addneedspaste) {
		submitpaste();
	}
}

static void
reopensignin(void)
{
	const char *argv[] = { "sxn-agent-account", "browse", addprivate ? "--private" : addurl,
	                       addprivate ? addurl : NULL, NULL };

	if (*addurl)
		spawn((char **)argv);
}

static void
startrename(int id)
{
	Line *l = &lines[id / MAXACCOUNTS];
	Account *a = &l->accounts[id % MAXACCOUNTS];

	snprintf(renameprov, sizeof renameprov, "%s", l->id);
	snprintf(renameacct, sizeof renameacct, "%s", a->id);
	snprintf(renametext, sizeof renametext, "%s", a->label);
	renamesel = 1;
	cursoron = 0;
	tiphit = -1;
	redraw();
}

/* Enter keeps a new, non-empty name, shown at once; the record catches up
 * when sxn-agent-account has renamed it and the limits are read again. */
static void
finishrename(int save)
{
	char label[sizeof renametext];
	int i, j;

	if (!*renameacct)
		return;
	snprintf(label, sizeof label, "%s", renametext);
	g_strstrip(label);
	for (i = 0; save && *label && i < nlines; i++) {
		if (strcmp(lines[i].id, renameprov))
			continue;
		for (j = 0; j < lines[i].naccounts; j++) {
			Account *a = &lines[i].accounts[j];
			char *argv[] = { "sxn-agent-account", "rename", renameprov, a->id, label, NULL };

			if (strcmp(a->id, renameacct) || !strcmp(a->label, label))
				continue;
			snprintf(a->label, sizeof a->label, "%s", label);
			spawn(argv);
		}
	}
	*renameprov = *renameacct = *renametext = '\0';
	redraw();
}

static void
activate(int kind, int index)
{
	char *start[] = { "sxn-agent", "launch", NULL };

	switch (kind) {
	case H_ACCOUNT:
		startrename(index);
		break;
	case H_RENAME:
		renamesel = 0;
		redraw();
		break;
	case H_USE:
		useaccount(index);
		break;
	case H_AUTO:
		toggleauto(&lines[index / MAXACCOUNTS]);
		break;
	case H_ADD:
		if (adding && addstage == ADD_MORE)
			addstage = ADD_PICK, cursoron = 0, redraw();
		else
			setadding(!adding);
		break;
	case H_CHOICE:
		chooseadd(index);
		break;
	case H_PASTELINK:
		addneedspaste = 1;
		addchecking = 0;
		cursoron = 0;
		redraw();
		break;
	case H_REOPEN:
		reopensignin();
		break;
	case H_FIELDOK:
		submitfield();
		break;
	case H_HEROLAUNCH:
		spawn(start);
		quit();
		break;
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
	case H_MMARK:
	case H_MLAUNCH:
		modellaunch(index);
		break;
	case H_MPLAY:
		modelplay(index);
		break;
	case H_MSTAR:
		modelstar(index);
		break;
	case H_MREMOVE:
		modelremove(index);
		break;
	case H_MPICK:
		pickmodel(index);
		break;
	case H_MCOLAB:
		opencolab();
		break;
	}
}

/* ------------------------------------------------------------- keyboard */

/* The rows the keys walk: the hero's buttons, each
 * line's mark, star and terminal and each of its accounts not in use
 * (Autoswitch, Use), then the starters two by two. On the add screen: the X,
 * then the subscriptions. */
typedef struct { int kind[4], index[4], n; } Row;

static int
rows(Row *out, int max)
{
	int n = 0, i, a;
	Row *r = &out[n++];

	r->n = 0;
	r->kind[r->n] = H_ADD, r->index[r->n++] = 0;
	if (adding) {
		if (addstage == ADD_PICK) {
			int g, k;

			for (g = G_SUB; g <= G_RUN; g++)
				for (i = k = 0; i < (int)LENGTH(choices); i++) {
					if (choices[i].group != g)
						continue;
					if (k++ % 4 == 0)
						r = &out[n++], r->n = 0;
					r->kind[r->n] = H_CHOICE, r->index[r->n++] = i;
				}
		} else if (addstage == ADD_MORE && addmore == G_MORELOCAL) {
			for (i = 0; i < nmodels; i++)
				if (!models[i].remote && modelfits(&models[i]))
					r = &out[n++], r->n = 0, r->kind[r->n] = H_MPICK, r->index[r->n++] = i;
		} else if (addstage == ADD_MORE) {
			for (i = 0; i < (int)LENGTH(choices); i++)
				if (choices[i].group == addmore)
					r = &out[n++], r->n = 0, r->kind[r->n] = H_CHOICE, r->index[r->n++] = i;
		} else if (signingin()) {
			if (pastelinkshown())
				r = &out[n++], r->n = 0, r->kind[r->n] = H_PASTELINK, r->index[r->n++] = 0;
			if (*addurl && !addchecking)
				r = &out[n++], r->n = 0, r->kind[r->n] = H_REOPEN, r->index[r->n++] = 0;
		}
		return n;
	}
	r->kind[r->n] = H_HEROLAUNCH, r->index[r->n++] = 0;
	for (i = 0; i < nlines && n < max; i++) {
		r = &out[n++];
		r->n = 0;
		r->kind[r->n] = H_MARK, r->index[r->n++] = i;
		if (harness(&lines[i])) {
			r->kind[r->n] = H_STAR, r->index[r->n++] = i;
			r->kind[r->n] = H_LAUNCH, r->index[r->n++] = i;
		}
		for (a = 0; a < lines[i].naccounts && n < max; a++) {
			if (lines[i].accounts[a].active)
				continue;
			r = &out[n++];
			r->n = 0;
			r->kind[r->n] = H_AUTO, r->index[r->n++] = i * MAXACCOUNTS + a;
			r->kind[r->n] = H_USE, r->index[r->n++] = i * MAXACCOUNTS + a;
		}
	}
	/* a model's buttons, then its Remove */
	for (i = 0; i < nmlines && n + 2 <= max; i++) {
		Model *m = &models[mlines[i]];

		r = &out[n];
		r->n = 0;
		if (m->remote)
			r->kind[r->n] = H_MCOLAB, r->index[r->n++] = mlines[i];
		if (!modelpassing(m))
			r->kind[r->n] = H_MPLAY, r->index[r->n++] = mlines[i];
		if (hasopencode && !m->speech) {
			r->kind[r->n] = H_MSTAR, r->index[r->n++] = mlines[i];
			r->kind[r->n] = H_MLAUNCH, r->index[r->n++] = mlines[i];
		}
		if (r->n)
			n++;
		if (strcmp(shown(m), "removing") && strcmp(shown(m), "forgetting")) {
			r = &out[n++];
			r->n = 0;
			r->kind[r->n] = H_MREMOVE, r->index[r->n++] = mlines[i];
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
	Row rs[MAXLINES * (MAXACCOUNTS + 1) + 2 * MAXMODELS + 8];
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

/* What's on the clipboard, for a code copied from the browser. */
static void
pasteclipboard(void)
{
	char *out = NULL, *p;
	size_t n = strlen(addfield);

	if (!g_spawn_command_line_sync(wl ? "wl-paste --no-newline" : "xsel --clipboard --output", &out, NULL, NULL,
	                               NULL) || !out)
		return;
	for (p = out; *p; p++)
		if (*p == '\n' || *p == '\r' || *p == '\t')
			*p = ' ';
	g_strstrip(out);
	snprintf(addfield + n, sizeof addfield - n, "%s", out);
	g_free(out);
}

/* Keys while the name or code field is shown: it takes them. */
static void
fieldkey(KeySym sym, const char *text, int len, unsigned int mods)
{
	size_t n = strlen(addfield);

	if (sym == XK_Escape) {
		setadding(0);
	} else if (sym == XK_Return || sym == XK_KP_Enter) {
		submitfield();
	} else if (sym == XK_BackSpace) {
		while (n > 0 && (addfield[n - 1] & 0xc0) == 0x80)
			n--;
		if (n > 0)
			addfield[n - 1] = '\0';
	} else if ((mods & ControlMask) && (sym == XK_u || sym == XK_U)) {
		memset(addfield, 0, sizeof addfield);
	} else if (((mods & ControlMask) && (sym == XK_v || sym == XK_V)) || ((mods & ShiftMask) && sym == XK_Insert)) {
		pasteclipboard();
	} else if (len > 0 && !(mods & ControlMask) && (unsigned char)text[0] >= 0x20 && text[0] != 0x7f) {
		if (n + len < sizeof addfield)
			memcpy(addfield + n, text, len), addfield[n + len] = '\0';
	}
	redraw();
}

/* Keys while a name is edited: the field takes them all. */
static void
renamekey(KeySym sym, const char *text, int len, unsigned int mods)
{
	size_t n = strlen(renametext);

	if (sym == XK_Escape) {
		finishrename(0);
		return;
	} else if (sym == XK_Return || sym == XK_KP_Enter) {
		finishrename(1);
		return;
	} else if ((mods & ControlMask) && (sym == XK_a || sym == XK_A)) {
		renamesel = 1;
	} else if (sym == XK_BackSpace) {
		if (renamesel)
			n = 0;
		while (n > 0 && (renametext[n - 1] & 0xc0) == 0x80)
			n--;
		if (n > 0)
			n--;
		renametext[n] = '\0';
		renamesel = 0;
	} else if ((mods & ControlMask) && (sym == XK_u || sym == XK_U)) {
		*renametext = '\0';
		renamesel = 0;
	} else if (sym == XK_Left || sym == XK_Right || sym == XK_Home || sym == XK_End) {
		renamesel = 0;
	} else if (len > 0 && !(mods & ControlMask) && (unsigned char)text[0] >= 0x20 && text[0] != 0x7f) {
		if (renamesel)
			n = 0, renamesel = 0;
		if (n + len < sizeof renametext)
			memcpy(renametext + n, text, len), renametext[n + len] = '\0';
		else
			renametext[n] = '\0';
	}
	redraw();
}

/* A key, with its text (len bytes) and the modifiers as X's mask. */
static void
keyact(KeySym sym, const char *text, int len, unsigned int state)
{
	if (adding && (addstage == ADD_NAME || (signingin() && addneedspaste))) {
		fieldkey(sym, text, len, state);
		return;
	}
	if (*renameacct) {
		renamekey(sym, text, len, state);
		return;
	}
	switch (sym) {
	case XK_Escape:
		if (adding && addstage == ADD_MORE)
			addstage = ADD_PICK, cursoron = 0, redraw();
		else if (adding)
			setadding(0);
		else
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
	case XK_m:
	case XK_M:
		/* Autoswitch for the picked account's agent, or the first with several */
		if (cursoron && (curkind == H_USE || curkind == H_AUTO))
			toggleauto(&lines[curindex / MAXACCOUNTS]);
		else
			for (int i = 0; i < nlines; i++)
				if (lines[i].naccounts) {
					toggleauto(&lines[i]);
					break;
				}
		break;
	default:
		/* 1 to 9: the line of that number */
		if (!adding && *text >= '1' && *text <= '9' && *text - '1' < nlines) {
			cursoron = 1;
			curindex = *text - '1';
			curkind = harness(&lines[curindex]) ? H_LAUNCH : H_MARK;
			redraw();
		}
		break;
	}
}

static void
keypress(XKeyEvent *e)
{
	KeySym sym;
	char text[8];
	int len = XLookupString(e, text, sizeof text - 1, &sym, NULL);

	if (dv_xlevelkey(e))
		return;
	text[len > 0 ? len : 0] = '\0';
	keyact(sym, text, len > 0 ? len : 0, e->state);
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

	/* a model's line counts from MAXLINES, by its place among them */
	for (i = 0; i < nhits; i++)
		if ((hits[i].kind == H_MARK || hits[i].kind == H_MMARK) && hits[i].r.y - 17 <= y) {
			line = hits[i].index;
			if (hits[i].kind == H_MMARK)
				for (int k = 0; k < nmlines; k++)
					if (mlines[k] == hits[i].index)
						line = MAXLINES + k;
		}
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
	               hits[i].kind == H_MARK || hits[i].kind == H_USE || hits[i].kind == H_AUTO ||
	               hits[i].kind == H_ADD || hits[i].kind == H_HEROLAUNCH || hits[i].kind == H_CHOICE ||
	               hits[i].kind == H_PASTELINK || hits[i].kind == H_REOPEN || hits[i].kind == H_FIELDOK ||
	               hits[i].kind == H_MMARK || hits[i].kind == H_MPLAY || hits[i].kind == H_MSTAR ||
	               hits[i].kind == H_MLAUNCH || hits[i].kind == H_MREMOVE || hits[i].kind == H_MPICK ||
	               hits[i].kind == H_MCOLAB)) {
		curkind = hits[i].kind;
		curindex = hits[i].index;
	}
	cursoron = 0;
	engagedline = line;
	if (wl)
		dv_wcursor(wsurf, i >= 0 && (hits[i].kind == H_ACCOUNT || hits[i].kind == H_RENAME) ? DV_WCURSORTEXT
		                                                                                   : DV_WCURSORDEFAULT);
	else
		XDefineCursor(dpy, win, i >= 0 && (hits[i].kind == H_ACCOUNT || hits[i].kind == H_RENAME) ? ibeam : ptrcursor);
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

/* A button at x, y on the card, at time ms. */
static void
press(int x, int y, unsigned int button, unsigned long time)
{
	int i;

	if (x < 0 || y < 0 || x >= width || y >= winh) {
		quit();
		return;
	}
	i = hitat(x, y);
	/* clicking away from the field leaves the name as it was */
	if (*renameacct && (i < 0 || hits[i].kind != H_RENAME)) {
		finishrename(0);
		i = hitat(x, y);
	}
	if (button != Button1)
		return;
	if (i >= 0)
		activate(hits[i].kind, hits[i].index);
}

static void
xevent(XEvent *ev, void *data)
{
	dv_xunits(ev, xk);
	switch (ev->type) {
	case Expose:
		if (!ev->xexpose.count)
			redraw();
		break;
	case KeyPress:
		keypress(&ev->xkey);
		break;
	case ButtonPress:
		press(ev->xbutton.x, ev->xbutton.y, ev->xbutton.button, ev->xbutton.time);
		break;
	case MotionNotify:
		motion(ev->xmotion.x, ev->xmotion.y);
		break;
	case EnterNotify:
		if (signingin())
			holdkeys(1);
		break;
	case LeaveNotify:
		if (signingin() && ev->xcrossing.mode == NotifyNormal)
			holdkeys(0);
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

static guint modelsid;

static gboolean
remodel(gpointer data)
{
	modelsid = 0;
	readmodels();
	redraw();
	return G_SOURCE_REMOVE;
}

/* sxn-models' runtime folder, its downloads or its choices changed: read
 * them once the burst is over (a download's file says so at most every
 * 800 ms, GIO's rate for changes). */
static void
modelschanged(GFileMonitor *m, GFile *f, GFile *other, GFileMonitorEvent ev, gpointer data)
{
	if (!modelsid)
		modelsid = g_timeout_add(50, remodel, NULL);
}

static void
watchmodels(void)
{
	const char *dirs[] = { modeldir, modelstore, modelconfig };
	GFileMonitor *monitor;
	GFile *dir;
	int i;

	if (!nmodels)
		return;
	g_mkdir_with_parents(modeldir, 0700);
	for (i = 0; i < (int)LENGTH(dirs); i++) {
		g_mkdir_with_parents(dirs[i], 0755);
		dir = g_file_new_for_path(dirs[i]);
		if ((monitor = g_file_monitor_directory(dir, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL)))
			g_signal_connect(monitor, "changed", G_CALLBACK(modelschanged), NULL);
		g_object_unref(dir);
	}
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

	dv_xmonitor(dpy, screen, xk, &mx, &my, &mw, &mh);
	x = anchor - width / 2;
	if (x > mx + mw - width - edge)
		x = mx + mw - width - edge;
	if (x < mx + edge)
		x = mx + edge;
	winx = x;
	winy = my + barheight + bargap;
}

/* ------------------------------------------------------------------ Wayland */

static void
wconfigure(DvWsurface *s, int w, int h, void *data)
{
	int x;

	if (!w || !h)
		quit(); /* its output went away */
	if (!anchorset)
		anchor = w / 2;
	x = anchor - width / 2;
	if (x > w - width - edge)
		x = w - width - edge;
	if (x < edge)
		x = edge;
	winx = x;
	winy = barheight + bargap;
	outh = h;
	redraw();
}

static void
winput(const DvWinput *e, void *data)
{
	switch (e->type) {
	case DV_WKEY:
		/* dwl leaves the keyboard here after the panel lets it go, until
		 * another window takes it: keys while a sign-in runs count only
		 * with the pointer over the card, as on X */
		if (signingin() && !kbdheld)
			break;
		keyact(e->sym, e->text, strlen(e->text), e->mods);
		break;
	case DV_WPRESS:
		press((int)floor(e->x) - winx, (int)floor(e->y) - winy, e->button, g_get_monotonic_time() / 1000);
		break;
	case DV_WENTER:
		if (signingin())
			holdkeys(1);
		/* fall through */
	case DV_WMOTION:
		motion(floor(e->x) - winx, floor(e->y) - winy);
		break;
	case DV_WLEAVE:
		if (signingin())
			holdkeys(0);
		px = py = -1;
		engagedline = -1;
		tiphit = -1;
		redraw();
		break;
	}
}

static int
wmain(void)
{
	GFile *dirfile;
	GFileMonitor *monitor;

	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;
	winh = 100;
	dv_winput(wl, winput, NULL);
	dv_wwatch(wl);
	wsurf = dv_wpanel(wl, "sxn-agents", wconfigure, NULL);
	dirfile = g_file_new_for_path(usagedir);
	if ((monitor = g_file_monitor_directory(dirfile, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL)))
		g_signal_connect(monitor, "changed", G_CALLBACK(changed), NULL);
	watchmodels();
	g_timeout_add(phrasems, nextphrase, NULL);
	g_timeout_add(tickms, tick, NULL);
	refresh(0);
	g_unix_signal_add(SIGTERM, stop, NULL);
	g_unix_signal_add(SIGINT, stop, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}

int
main(int argc, char *argv[])
{
	const char *barx = getenv("SXN_BAR_X");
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
			fputs("usage: sxn-agents [x]\n", stderr);
			return 2;
		}
	}
	if (getenv("WAYLAND_DISPLAY")) {
		if (!(wl = dv_wopen())) {
			fputs("sxn-agents: can't open the Wayland display\n", stderr);
			return 1;
		}
	} else if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-agents: can't open the display\n", stderr);
		return 1;
	}
	dv_themedefaults(&theme);
	dv_themeload(&theme);

	exe = g_file_read_link("/proc/self/exe", NULL);
	snprintf(exedir, sizeof exedir, "%s", exe ? exe : ".");
	if (strrchr(exedir, '/'))
		*strrchr(exedir, '/') = '\0';
	g_free(exe);
	snprintf(usagedir, sizeof usagedir, "%s/scionux/agents/usage", g_get_user_state_dir());
	g_mkdir_with_parents(usagedir, 0755);
	readrecords();
	readcatalogs();
	readmodels();
	readdefault();
	if (wl) {
		anchorset = xarg >= 0 || barx;
		anchor = xarg >= 0 ? xarg : barx ? atoi(barx) : 0;
		return wmain();
	}
	screen = DefaultScreen(dpy);
	xk = dv_xscale(dpy);
	dv_iconscale(xk);
	root = RootWindow(dpy, screen);

	XQueryPointer(dpy, root, &dummy, &dummy, &rx, &ry, &wx, &wy, &mask);
	anchor = (int)((xarg >= 0 ? xarg : barx ? atoi(barx) : rx) / xk); /* on the root: pixels */
	place();
	ox = oy = DV_POPUPBORDER + DV_POPUPPAD;
	cw = width - 2 * ox;

	dv_xvisual(dpy, screen, &vis);
	winh = 1;
	win = dv_xpopup(dpy, screen, &vis, winx, winy, width, winh, xk, "sxn-agents", "DROPDOWN_MENU");
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask | EnterWindowMask |
	                       LeaveWindowMask);
	ptrcursor = XCreateFontCursor(dpy, XC_left_ptr);
	ibeam = XCreateFontCursor(dpy, XC_xterm);
	XDefineCursor(dpy, win, ptrcursor);
	surface = dv_xsurface(dpy, win, vis.visual, width, winh, xk);
	resize();
	XMapRaised(dpy, win);
	XFlush(dpy);
	grabbed = dv_xgrab(dpy, win, grabmask, None);
	if (!(grabbed & DV_GRABKEYBOARD)) {
		fputs("sxn-agents: can't take the keyboard\n", stderr);
		return 1;
	}

	dirfile = g_file_new_for_path(usagedir);
	if ((monitor = g_file_monitor_directory(dirfile, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL)))
		g_signal_connect(monitor, "changed", G_CALLBACK(changed), NULL);
	watchmodels();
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
