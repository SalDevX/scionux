/* The Colab panel's demo backend: an invented account and machine, acting
 * out a start and a release, for testing and screenshots. It writes
 * nothing. SXN_COLABDEMO picks a starting state: off (the default), asking,
 * setup, running, reconnecting, failed, signin, noanswer, nocli, checking,
 * whisper (Whisper alone running). */
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scionux.h"
#include "colab.h"

static const char *setuplines[] = {
	"GPU: Tesla T4, 15360 MiB", "Fetching llama.cpp b13042 for CUDA", "Fetching qwen3.5-9b",
	"Loading qwen3.5-9b and whisper-large-v3-turbo", "Warming up the GPU", "qwen3.5-9b is ready",
};
static guint stepid;
static int step;

static void
phase(const char *ph, const char *detail)
{
	snprintf(co.phase, sizeof co.phase, "%s", ph);
	snprintf(co.detail, sizeof co.detail, "%s", detail);
}

static int
needed(void)
{
	int i;

	for (i = 0; i < co.nmodels; i++)
		if (!strcmp(co.models[i].name, co.text))
			return co.models[i].need;
	return GPU_T4;
}

static void
machine(void)
{
	int need = needed();

	snprintf(co.model, sizeof co.model, "%s", co.text);
	co.mgpu = co.gpu < 0 || co.gpu < need ? need : co.gpu;
	co.mwhisper = co.whisper || !strcmp(co.text, "none");
	co.rate = co.rates[co.mgpu];
}

static gboolean
next(gpointer data)
{
	char detail[96];

	if (!strcmp(co.phase, "asking")) {
		phase("setup", setuplines[step = 0]);
	} else if (!strcmp(co.phase, "setup") && ++step < (int)G_N_ELEMENTS(setuplines)) {
		phase("setup", setuplines[step]);
	} else if (!strcmp(co.phase, "setup")) {
		if (!co.rates[co.mgpu])
			co.rates[co.mgpu] = co.mgpu == GPU_T4 ? 1.32 : co.mgpu == GPU_G4 ? 10.05 : 4.8;
		co.rate = co.rates[co.mgpu];
		snprintf(detail, sizeof detail, "%s · %.2f units an hour", gpunames[co.mgpu], co.rate);
		phase("running", detail);
		co.since = co.used = time(NULL);
		stepid = 0;
		colabchanged();
		return G_SOURCE_REMOVE;
	} else if (!strcmp(co.phase, "releasing")) {
		*co.model = '\0';
		co.mgpu = -1, co.since = co.used = 0;
		phase("", "");
		stepid = 0;
		colabchanged();
		return G_SOURCE_REMOVE;
	}
	colabchanged();
	return G_SOURCE_CONTINUE;
}

static void
later(void)
{
	if (stepid)
		g_source_remove(stepid);
	stepid = g_timeout_add(1200, next, NULL);
}

static int
start(void)
{
	char *exe = g_file_read_link("/proc/self/exe", NULL), *dir, *root;
	const char *s = getenv("SXN_COLABDEMO");
	int g;

	if (exe) {
		dir = g_path_get_dirname(exe);
		root = g_path_get_dirname(dir);
		readcatalogs(root);
		g_free(root);
		g_free(dir);
		g_free(exe);
	}
	s = s ? s : "off";
	co.cli = strcmp(s, "nocli") != 0;
	co.account = !strcmp(s, "signin") ? ACCOUNT_SIGNIN : !strcmp(s, "noanswer") ? ACCOUNT_NOANSWER
	           : !strcmp(s, "checking") || !co.cli ? ACCOUNT_CHECKING : ACCOUNT_OK;
	co.balance = 153.09;
	for (g = 0; g < NGPUS; g++)
		co.offered[g] = co.account == ACCOUNT_OK ? g != GPU_H100 : -1;
	co.rates[GPU_T4] = 1.32;
	snprintf(co.text, sizeof co.text, "%s", co.nmodels ? co.models[0].name : "none");
	co.gpu = -1, co.whisper = 1, co.idle = 30, co.mgpu = -1;
	if (!strcmp(s, "whisper"))
		snprintf(co.text, sizeof co.text, "none");
	if (!strcmp(s, "asking")) {
		machine();
		phase("asking", "Asking Colab for a T4 machine");
	} else if (!strcmp(s, "setup")) {
		machine();
		phase("setup", setuplines[step = 2]);
	} else if (!strcmp(s, "running") || !strcmp(s, "whisper")) {
		machine();
		phase("running", "T4 · 1.32 units an hour");
		co.since = time(NULL) - 72 * 60;
		co.used = time(NULL) - 4 * 60;
	} else if (!strcmp(s, "reconnecting")) {
		machine();
		phase("reconnecting", "T4 · 1.32 units an hour");
		co.since = time(NULL) - 20 * 60;
		co.used = time(NULL) - 60;
	} else if (!strcmp(s, "failed")) {
		snprintf(co.model, sizeof co.model, "%s", co.text);
		phase("failed", "Colab didn't give an A100 machine");
	}
	return 1;
}

static void
refresh(void)
{
}

static void
save(void)
{
	colabchanged();
}

static void
run(void)
{
	machine();
	phase("asking", "Asking Colab for a T4 machine");
	snprintf(co.detail, sizeof co.detail, "Asking Colab for %s %s machine",
	         article(co.mgpu), gpunames[co.mgpu]);
	later();
	colabchanged();
}

static void
stop(void)
{
	phase("releasing", "");
	later();
	colabchanged();
}

static void
signin(void)
{
}

const Backend demo = { start, refresh, save, run, stop, signin };
