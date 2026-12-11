# sxn-calendar: the clock panel

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-calendar: sxn-calendar.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-calendar.c $(LDLIBS)

clean:
	rm -f sxn-calendar

.PHONY: clean
