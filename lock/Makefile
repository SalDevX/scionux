# sxn-lock: the lock screen, for the dwm and dwl sessions

PKGS    = x11 xinerama xrandr cairo cairo-xlib pangocairo gdk-pixbuf-2.0 pam
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-lock: sxn-lock.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-lock.c $(LDLIBS)

clean:
	rm -f sxn-lock

.PHONY: clean
