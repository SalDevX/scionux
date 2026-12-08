# devos-agents: Omarchy's agents panel for the dwm session

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gio-2.0 json-glib-1.0 librsvg-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

devos-agents: devos-agents.c config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ devos-agents.c $(LDLIBS)

clean:
	rm -f devos-agents

.PHONY: clean
