# sxn-notify: the notification daemon, for the dwm and dwl sessions

PKGS    = x11 xext xinerama cairo cairo-xlib pangocairo librsvg-2.0 gio-2.0 gio-unix-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-notify: sxn-notify.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-notify.c $(LDLIBS)

clean:
	rm -f sxn-notify

.PHONY: clean
