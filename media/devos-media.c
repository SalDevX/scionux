/* devos-media: what's playing, as Omarchy's media service.
 *
 *   devos-media daemon                       follow the players (the session runs it)
 *   devos-media play-pause|play|pause|next|previous
 *   devos-media select <player>              the one the controls and the bar follow
 *   devos-media source next|previous         the same, stepping through the players
 *   devos-media source switch|switch-previous  ...moving the playing along with it
 *   devos-media status                       the state, as the daemon publishes it
 *   devos-media [--demo] [x]                 the card under the bar (devos-panel media)
 *
 * The commands go to the daemon; without one, the first five fall back to
 * playerctl. The card's --demo invents players (DEVOS_MEDIADEMO: playing,
 * paused, several, nothing, noart, long). */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "devos.h"
#include "media.h"

static const struct { const char *word, *action, *playerctl; } commands[] = {
	{ "play-pause", "playPause", "play-pause" },
	{ "play", "play", "play" },
	{ "pause", "pause", "pause" },
	{ "next", "next", "next" },
	{ "previous", "previous", "previous" },
};

static int
usage(void)
{
	fputs("usage: devos-media daemon | play-pause | play | pause | next | previous | select <player>\n"
	      "       devos-media source next|previous|switch|switch-previous | status | [--demo] [x]\n", stderr);
	return 2;
}

static int
sendrequest(const char *action, const char *key, const char *playerctl)
{
	Display *dpy = NULL;
	char *line;
	Window root;
	int wl = getenv("WAYLAND_DISPLAY") != NULL, sent = 0;

	if (asprintf(&line, "%s\t%s\n", action, key ? key : "") < 0)
		return 1;
	/* under Wayland the daemon's FIFO, which fails when it isn't running */
	if (wl)
		sent = dv_runsend("media-request", line) == 0;
	else if ((dpy = XOpenDisplay(NULL)) && dv_xowned(dpy, dv_xselection(dpy, DefaultScreen(dpy), OWNER_PREFIX)))
		sent = 1;
	if (!sent) {
		if (playerctl) {
			execlp("playerctl", "playerctl", playerctl, (char *)NULL);
			perror("devos-media: playerctl");
		} else {
			fputs("devos-media: the daemon isn't running\n", stderr);
		}
		return 1;
	}
	if (wl) {
		free(line);
		return 0;
	}
	root = DefaultRootWindow(dpy);
	XChangeProperty(dpy, root, XInternAtom(dpy, REQUEST_ATOM, False), XInternAtom(dpy, "UTF8_STRING", False), 8,
	                PropModeAppend, (unsigned char *)line, strlen(line));
	XCloseDisplay(dpy);
	free(line);
	return 0;
}

static int
status(void)
{
	Display *dpy;
	DvMedia m;
	int i;

	if (getenv("WAYLAND_DISPLAY"))
		dv_runmedia(&m);
	else if ((dpy = XOpenDisplay(NULL)))
		dv_xmedia(dpy, DefaultRootWindow(dpy), &m);
	else
		return 1;
	for (i = 0; i < m.n; i++)
		printf("%s%s\t%s\t%s\t%s\t%s\n", i == m.active ? "* " : "  ", m.p[i].key,
		       m.p[i].flags & DV_MPLAYING ? "playing" : "paused", m.p[i].identity, m.p[i].title, m.p[i].artist);
	return 0;
}

int
main(int argc, char *argv[])
{
	unsigned i;
	int demo = 0, x = -1;

	if (argc >= 2 && !strcmp(argv[1], "daemon"))
		return argc == 2 ? daemonmain() : usage();
	if (argc >= 2 && !strcmp(argv[1], "status"))
		return status();
	if (argc == 3 && !strcmp(argv[1], "select"))
		return sendrequest("select", argv[2], NULL);
	if (argc == 3 && !strcmp(argv[1], "source")) {
		if (!strcmp(argv[2], "next"))
			return sendrequest("sourceNext", NULL, NULL);
		if (!strcmp(argv[2], "previous"))
			return sendrequest("sourcePrevious", NULL, NULL);
		if (!strcmp(argv[2], "switch"))
			return sendrequest("sourceSwitch", NULL, NULL);
		if (!strcmp(argv[2], "switch-previous"))
			return sendrequest("sourceSwitchPrevious", NULL, NULL);
		return usage();
	}
	for (i = 0; argc == 2 && i < sizeof commands / sizeof *commands; i++)
		if (!strcmp(argv[1], commands[i].word))
			return sendrequest(commands[i].action, NULL, commands[i].playerctl);
	for (i = 1; i < (unsigned)argc; i++) {
		if (!strcmp(argv[i], "--demo"))
			demo = 1;
		else if (argv[i][0] >= '0' && argv[i][0] <= '9')
			x = atoi(argv[i]);
		else
			return usage();
	}
	return popupmain(demo, x);
}
