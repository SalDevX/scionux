# devos-calendar: Omarchy's clock panel for the dwm session

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

devos-calendar: devos-calendar.c config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ devos-calendar.c $(LDLIBS)

clean:
	rm -f devos-calendar

.PHONY: clean
