/*
 * sxn-copy: puts a picture or another file on X's clipboard, for sxn-ui
 * copyfile (under dwl that is wl-copy's work; text goes through xsel).
 *
 *   sxn-copy <type> <file>     such as sxn-copy image/gif party.gif
 *
 * A paste can take it as the picture itself (the type given) or as the file
 * (text/uri-list, and the file managers' own form of it): a browser takes a
 * GIF only as a file. The picture is read whole at once, so the file may go;
 * something larger than one X request is given in pieces (INCR, as the ICCCM
 * has it). It returns once it owns the clipboard and a child stays to answer,
 * until something else is copied.
 */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
#define PIECE (256 * 1024)

typedef struct {   /* one paste being given in pieces */
	Window to;
	Atom property, type;
	const unsigned char *data;
	size_t len, at;
} Transfer;

static Display *dpy;
static Window win;
static Atom clipboard, targets, timestamp, incr, picture, urilist, copiedfiles;
static const unsigned char *pic;
static size_t piclen;
static char uris[3 * PATH_MAX + 16], copied[3 * PATH_MAX + 16];
static Transfer transfers[16];
static Time owned;

/* A window that asked and is gone already. */
static int
ignore(Display *d, XErrorEvent *e)
{
	return 0;
}

static void
fileuri(char *out, size_t size, const char *path)
{
	size_t n = snprintf(out, size, "file://");

	for (; *path && n + 4 < size; path++)
		if (strchr("/-_.~", *path) || (*path >= '0' && *path <= '9')
				|| (*path >= 'a' && *path <= 'z') || (*path >= 'A' && *path <= 'Z'))
			out[n++] = *path;
		else
			n += snprintf(out + n, size - n, "%%%02X", (unsigned char)*path);
	out[n] = '\0';
}

/* Gives data as property on to; whole, or in pieces (nextpiece). */
static int
give(Window to, Atom property, Atom type, const unsigned char *data, size_t len)
{
	unsigned long size = len;
	size_t i;

	if (len <= PIECE) {
		XChangeProperty(dpy, to, property, type, 8, PropModeReplace, data, len);
		return 1;
	}
	for (i = 0; i < LENGTH(transfers) && transfers[i].data; i++);
	if (i == LENGTH(transfers))
		return 0;
	transfers[i] = (Transfer){ to, property, type, data, len, 0 };
	XSelectInput(dpy, to, PropertyChangeMask | StructureNotifyMask);
	XChangeProperty(dpy, to, property, incr, 32, PropModeReplace, (unsigned char *)&size, 1);
	return 1;
}

/* It has taken the last piece: the next, and an empty one at the end. */
static void
nextpiece(Window to, Atom property)
{
	Transfer *t;
	size_t i, n;

	for (i = 0; i < LENGTH(transfers); i++) {
		t = &transfers[i];
		if (!t->data || t->to != to || t->property != property)
			continue;
		n = t->len - t->at < PIECE ? t->len - t->at : PIECE;
		XChangeProperty(dpy, to, property, t->type, 8, PropModeReplace, t->data + t->at, n);
		t->at += n;
		if (!n)
			t->data = NULL;
		return;
	}
}

static void
answer(XSelectionRequestEvent *r)
{
	Atom list[] = { targets, timestamp, picture, urilist, copiedfiles };
	Atom property = r->property ? r->property : r->target;
	XSelectionEvent e = { .type = SelectionNotify, .requestor = r->requestor,
		.selection = r->selection, .target = r->target, .property = property, .time = r->time };
	int ok = 1;

	if (r->target == targets)
		XChangeProperty(dpy, r->requestor, property, XA_ATOM, 32, PropModeReplace,
			(unsigned char *)list, LENGTH(list));
	else if (r->target == timestamp)
		XChangeProperty(dpy, r->requestor, property, XA_INTEGER, 32, PropModeReplace,
			(unsigned char *)&owned, 1);
	else if (r->target == picture)
		ok = give(r->requestor, property, picture, pic, piclen);
	else if (r->target == urilist)
		ok = give(r->requestor, property, urilist, (unsigned char *)uris, strlen(uris));
	else if (r->target == copiedfiles)
		ok = give(r->requestor, property, copiedfiles, (unsigned char *)copied, strlen(copied));
	else
		ok = 0;
	if (!ok)
		e.property = None;
	XSendEvent(dpy, r->requestor, False, 0, (XEvent *)&e);
}

static int
busy(void)
{
	size_t i;

	for (i = 0; i < LENGTH(transfers); i++)
		if (transfers[i].data)
			return 1;
	return 0;
}

int
main(int argc, char *argv[])
{
	char path[PATH_MAX], uri[3 * PATH_MAX];
	struct stat st;
	XEvent ev;
	size_t i;
	int fd, lost = 0;

	if (argc != 3) {
		fputs("usage: sxn-copy <type> <file>\n", stderr);
		return 2;
	}
	if (!realpath(argv[2], path) || (fd = open(path, O_RDONLY | O_CLOEXEC)) < 0
			|| fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || !st.st_size) {
		fprintf(stderr, "sxn-copy: can't read %s\n", argv[2]);
		return 1;
	}
	/* a copy of its own: the file may be written to or cut short later */
	pic = mmap(NULL, st.st_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (pic == MAP_FAILED)
		return 1;
	for (piclen = 0; piclen < (size_t)st.st_size;) {
		ssize_t n = read(fd, (unsigned char *)pic + piclen, st.st_size - piclen);

		if (n <= 0)
			break;
		piclen += n;
	}
	close(fd);
	if (!(dpy = XOpenDisplay(NULL))) {
		fputs("sxn-copy: no display\n", stderr);
		return 1;
	}
	XSetErrorHandler(ignore);
	fileuri(uri, sizeof uri, path);
	snprintf(uris, sizeof uris, "%s\r\n", uri);
	snprintf(copied, sizeof copied, "copy\n%s", uri);
	clipboard = XInternAtom(dpy, "CLIPBOARD", False);
	targets = XInternAtom(dpy, "TARGETS", False);
	timestamp = XInternAtom(dpy, "TIMESTAMP", False);
	incr = XInternAtom(dpy, "INCR", False);
	picture = XInternAtom(dpy, argv[1], False);
	urilist = XInternAtom(dpy, "text/uri-list", False);
	copiedfiles = XInternAtom(dpy, "x-special/gnome-copied-files", False);
	win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), -1, -1, 1, 1, 0, 0, 0);

	/* the server's time, from a property written for it */
	XSelectInput(dpy, win, PropertyChangeMask);
	XChangeProperty(dpy, win, clipboard, XA_STRING, 8, PropModeReplace, (unsigned char *)"", 0);
	XWindowEvent(dpy, win, PropertyChangeMask, &ev);
	owned = ev.xproperty.time;
	XSetSelectionOwner(dpy, clipboard, win, owned);
	if (XGetSelectionOwner(dpy, clipboard) != win)
		return 1;
	XFlush(dpy);

	switch (fork()) {   /* the child goes on with the connection */
	case -1: return 1;
	case 0: break;
	default: _exit(0);
	}
	setsid();
	if ((fd = open("/dev/null", O_RDWR)) >= 0) {
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		if (fd > 2)
			close(fd);
	}
	while (!lost || busy()) {
		XNextEvent(dpy, &ev);
		if (ev.type == SelectionRequest)
			answer(&ev.xselectionrequest);
		else if (ev.type == SelectionClear)
			lost = 1;
		else if (ev.type == PropertyNotify && ev.xproperty.state == PropertyDelete)
			nextpiece(ev.xproperty.window, ev.xproperty.atom);
		else if (ev.type == DestroyNotify)
			for (i = 0; i < LENGTH(transfers); i++)
				if (transfers[i].to == ev.xdestroywindow.window)
					transfers[i].data = NULL;
	}
	return 0;
}
