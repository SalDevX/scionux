# sxn-polkit: the polkit dialog, for the dwm and dwl sessions

PKGS    = x11 xinerama cairo cairo-xlib pangocairo polkit-agent-1 gio-unix-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-polkit: sxn-polkit.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-polkit.c $(LDLIBS)

clean:
	rm -f sxn-polkit

.PHONY: clean
