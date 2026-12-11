# sxn-agents: the agents panel

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gio-2.0 json-glib-1.0 librsvg-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-agents: sxn-agents.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-agents.c $(LDLIBS)

clean:
	rm -f sxn-agents

.PHONY: clean
