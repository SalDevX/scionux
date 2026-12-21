/* The Colab panel's backend: what sxn-models writes, followed with
 * GFileMonitor. Its settings are in ~/.config/scionux/models (remote-text,
 * remote-gpu, remote-speech, remote-idle), what the machine is doing in the
 * runtime folder's sxn-models/ (colab, colab-machine, colab-used,
 * colab-account) and each GPU's rate, learned while it ran, in the state
 * folder's scionux/models/colab-rates. What's clicked runs sxn-models in a
 * session of its own (setsid -f), so a machine's setup goes on after the
 * panel closes. */
#include <gio/gio.h>
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "scionux.h"
#include "colab.h"

const char *gpunames[NGPUS] = { "T4", "L4", "A100", "H100", "G4" };
Colab co;

static char *configdir, *rundir, *statedir;
static GFileMonitor *monitors[3];
static guint readid, checkid;
static int asked;                    /* the balance asked for since opening */

/* A GPU's article, as spoken: a T4, a G4, an L4, an A100, an H100. */
const char *
article(int gpu)
{
	return gpu == GPU_T4 || gpu == GPU_G4 ? "a" : "an";
}

int
gpuindex(const char *name)
{
	int i;

	for (i = 0; name && i < NGPUS; i++)
		if (!strcasecmp(name, gpunames[i]))
			return i;
	return -1;
}

/* Colab's catalog, then this machine's text models, which a GPU runs too;
 * Whisper is Colab's speech model. */
void
readcatalogs(const char *root)
{
	DvModelEntry e[MAXMODELS];
	char *path;
	int n, i, local;

	co.nmodels = 0;
	for (local = 0; local < 2; local++) {
		path = local ? g_build_filename(root, "models", "catalog", NULL)
		             : g_build_filename(root, "models", "colab", "catalog", NULL);
		n = dv_catalog(path, e, MAXMODELS);
		g_free(path);
		for (i = 0; i < n && co.nmodels < MAXMODELS; i++) {
			Cmodel *m;

			if (strcmp(e[i].kind, "text")) {
				if (!local && !*co.speech) {
					dv_modeltitle(e[i].name, co.speech, sizeof co.speech);
					co.speechgib = e[i].gib;
				}
				continue;
			}
			m = &co.models[co.nmodels++];
			memset(m, 0, sizeof *m);
			g_strlcpy(m->name, e[i].name, sizeof m->name);
			dv_modeltitle(e[i].name, m->title, sizeof m->title);
			m->gib = e[i].gib;
			m->here = local;
			m->need = local ? GPU_T4 : gpuindex(e[i].last);
			if (m->need < 0)
				m->need = GPU_T4;
			snprintf(m->about, sizeof m->about, "%s", local ? "Also runs on this Mac" : e[i].about);
		}
	}
}

/* A file's text without its last newline, or NULL. */
static char *
readfile(const char *dir, const char *name)
{
	char *path = g_build_filename(dir, name, NULL), *text = NULL;

	if (!g_file_get_contents(path, &text, NULL, NULL))
		text = NULL;
	else
		g_strchomp(text);
	g_free(path);
	return text;
}

static int
known(const char *name)
{
	int i;

	if (!strcmp(name, "none"))
		return 1;
	for (i = 0; i < co.nmodels; i++)
		if (!strcmp(co.models[i].name, name))
			return 1;
	return 0;
}

static int
hascli(void)
{
	char *path = g_find_program_in_path("colab");
	int ok = path != NULL;

	g_free(path);
	if (!ok) {
		path = g_build_filename(g_get_home_dir(), ".local", "bin", "colab", NULL);
		ok = access(path, X_OK) == 0;
		g_free(path);
	}
	return ok;
}

/* The account: key and value lines (balance, rate, machines, eligible,
 * ineligible, problem, checked). */
static void
readaccount(time_t *checked)
{
	char *text = readfile(rundir, "colab-account"), **ls, **f;
	int i, g;

	*checked = 0;
	co.account = ACCOUNT_CHECKING;
	for (g = 0; g < NGPUS; g++)
		co.offered[g] = -1;
	if (!text)
		return;
	ls = g_strsplit(text, "\n", -1);
	for (i = 0; ls[i]; i++) {
		f = g_strsplit(ls[i], "\t", 2);
		if (f[0] && f[1]) {
			if (!strcmp(f[0], "balance")) {
				co.balance = g_ascii_strtod(f[1], NULL);
				co.account = ACCOUNT_OK;
			} else if (!strcmp(f[0], "problem")) {
				co.account = !strcmp(f[1], "signin") ? ACCOUNT_SIGNIN : ACCOUNT_NOANSWER;
			} else if (!strcmp(f[0], "checked")) {
				*checked = (time_t)g_ascii_strtoll(f[1], NULL, 10);
			} else if (!strcmp(f[0], "eligible") || !strcmp(f[0], "ineligible")) {
				char **gs = g_strsplit(f[1], " ", -1);
				int j;

				for (j = 0; gs[j]; j++)
					if ((g = gpuindex(gs[j])) >= 0)
						co.offered[g] = !strcmp(f[0], "eligible");
				g_strfreev(gs);
			}
		}
		g_strfreev(f);
	}
	g_strfreev(ls);
	g_free(text);
}

static void
readall(void)
{
	char *t, **f;
	time_t checked;
	int g, i;

	/* the choice */
	t = readfile(configdir, "remote-text");
	snprintf(co.text, sizeof co.text, "%s", t && known(t) ? t : co.nmodels ? co.models[0].name : "none");
	g_free(t);
	t = readfile(configdir, "remote-gpu");
	co.gpu = t ? gpuindex(t) : -1;
	g_free(t);
	t = readfile(configdir, "remote-speech");
	co.whisper = !(t && !strcmp(t, "off"));
	g_free(t);
	t = readfile(configdir, "remote-idle");
	co.idle = t && *t && strspn(t, "0123456789") == strlen(t) ? atoi(t) : 30;
	g_free(t);

	/* the machine */
	*co.model = *co.phase = *co.detail = '\0';
	if ((t = readfile(rundir, "colab"))) {
		f = g_strsplit(t, "\t", 3);
		if (f[0] && f[1]) {
			snprintf(co.model, sizeof co.model, "%s", f[0]);
			snprintf(co.phase, sizeof co.phase, "%s", f[1]);
			snprintf(co.detail, sizeof co.detail, "%s", f[2] ? f[2] : "");
		}
		g_strfreev(f);
		g_free(t);
	}
	co.mgpu = -1, co.mwhisper = 0, co.since = 0, co.rate = 0;
	if ((t = readfile(rundir, "colab-machine"))) {
		f = g_strsplit(t, "\t", 6); /* gpu, since, rate, speech, the context asked */
		for (i = 0; f[i]; i++)
			;
		if (i >= 1)
			co.mgpu = gpuindex(f[0]);
		if (i >= 2)
			co.since = (time_t)g_ascii_strtoll(f[1], NULL, 10);
		if (i >= 3)
			co.rate = g_ascii_strtod(f[2], NULL);
		if (i >= 4)
			co.mwhisper = *f[3] && strcmp(f[3], "-");
		g_strfreev(f);
		g_free(t);
	}
	t = readfile(rundir, "colab-used");
	co.used = t ? (time_t)g_ascii_strtoll(t, NULL, 10) : 0;
	g_free(t);

	/* the account, and the rates learned */
	co.cli = hascli();
	readaccount(&checked);
	for (g = 0; g < NGPUS; g++)
		co.rates[g] = 0;
	if ((t = readfile(statedir, "colab-rates"))) {
		char **ls = g_strsplit(t, "\n", -1);

		for (i = 0; ls[i]; i++) {
			f = g_strsplit(ls[i], "\t", 2);
			if (f[0] && f[1] && (g = gpuindex(f[0])) >= 0)
				co.rates[g] = g_ascii_strtod(f[1], NULL);
			g_strfreev(f);
		}
		g_strfreev(ls);
		g_free(t);
	}
	if (co.mgpu >= 0 && co.rate > 0)
		co.rates[co.mgpu] = co.rate;
	/* asked once an open, unless it was asked a minute ago */
	if (!asked && co.cli && time(NULL) - checked > 60) {
		asked = 1;
		models.refresh();
	}
	colabchanged();
}

static gboolean
readnow(gpointer data)
{
	readid = 0;
	readall();
	return G_SOURCE_REMOVE;
}

/* a burst of changes read once */
static void
changed(GFileMonitor *m, GFile *file, GFile *other, GFileMonitorEvent ev, gpointer data)
{
	if (!readid)
		readid = g_timeout_add(50, readnow, NULL);
}

static void
run(char **argv, GSpawnFlags flags)
{
	GError *err = NULL;

	if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | flags, NULL, NULL, NULL, &err)) {
		fprintf(stderr, "sxn-colab: %s\n", err->message);
		g_error_free(err);
	}
}

static int
start(void)
{
	char *exe = g_file_read_link("/proc/self/exe", NULL), *dir, *root;
	const char *dirs[3];
	int i;

	if (!exe)
		return 0;
	dir = g_path_get_dirname(exe);
	root = g_path_get_dirname(dir);
	readcatalogs(root);
	g_free(root);
	g_free(dir);
	g_free(exe);
	configdir = g_build_filename(g_get_home_dir(), ".config", "scionux", "models", NULL);
	rundir = g_build_filename(g_get_user_runtime_dir(), "sxn-models", NULL);
	statedir = g_build_filename(g_get_user_state_dir(), "scionux", "models", NULL);
	dirs[0] = configdir, dirs[1] = rundir, dirs[2] = statedir;
	for (i = 0; i < 3; i++) {
		GFile *f;

		g_mkdir_with_parents(dirs[i], 0700);
		f = g_file_new_for_path(dirs[i]);
		monitors[i] = g_file_monitor_directory(f, G_FILE_MONITOR_NONE, NULL, NULL);
		if (monitors[i]) {
			g_file_monitor_set_rate_limit(monitors[i], 200);
			g_signal_connect(monitors[i], "changed", G_CALLBACK(changed), NULL);
		}
		g_object_unref(f);
	}
	readall();
	return 1;
}

static gboolean
checkdone(gpointer data)
{
	checkid = 0;
	return G_SOURCE_REMOVE;
}

/* sxn-models remote usage writes colab-account, which the monitor sees */
static void
refresh(void)
{
	char *argv[] = { "sxn-models", "remote", "usage", NULL };

	if (checkid)
		return;
	checkid = g_timeout_add_seconds(10, checkdone, NULL);
	run(argv, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL);
}

static void
put(const char *name, const char *value)
{
	char *path = g_build_filename(configdir, name, NULL), *text;

	if (value) {
		text = g_strconcat(value, "\n", NULL);
		g_file_set_contents(path, text, -1, NULL);
		g_free(text);
	} else {
		unlink(path);
	}
	g_free(path);
}

static void
save(void)
{
	char idle[16];

	g_mkdir_with_parents(configdir, 0700);
	put("remote-text", co.text);
	put("remote-gpu", co.gpu >= 0 ? gpunames[co.gpu] : NULL);
	put("remote-speech", co.whisper ? NULL : "off");
	snprintf(idle, sizeof idle, "%d", co.idle);
	put("remote-idle", idle);
}

static void
runit(void)
{
	char *argv[] = { "setsid", "-f", "sxn-models", "remote", "start", NULL };

	run(argv, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL);
}

static void
stop(void)
{
	char *argv[] = { "setsid", "-f", "sxn-models", "remote", "stop", NULL };

	run(argv, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL);
}

static void
signin(void)
{
	char *argv[] = { "setsid", "-f", "sxn-ui", "term", "sxn-terminal", "sxn-models", "remote", "signin", NULL };

	run(argv, 0);
}

const Backend models = { start, refresh, save, runit, stop, signin };
