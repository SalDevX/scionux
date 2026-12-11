# sxn-menu: the session's menus, in place of dmenu

PKGS    = x11 xinerama cairo cairo-xlib pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-menu: sxn-menu.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-menu.c $(LDLIBS)

clean:
	rm -f sxn-menu

.PHONY: clean
