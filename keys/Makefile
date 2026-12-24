# sxn-shortcuts: every shortcut, by category, to find and run (Super + K)

PKGS    = x11 xinerama cairo cairo-xlib pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-shortcuts: sxn-shortcuts.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-shortcuts.c $(LDLIBS)

clean:
	rm -f sxn-shortcuts

.PHONY: clean
