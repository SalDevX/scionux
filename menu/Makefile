# devos-menu: Omarchy's select menu for the dwm session, in place of dmenu

PKGS    = x11 xinerama cairo cairo-xlib pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

devos-menu: devos-menu.c config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ devos-menu.c $(LDLIBS)

clean:
	rm -f devos-menu

.PHONY: clean
