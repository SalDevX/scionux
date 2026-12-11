# sxn-power: the power panel

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gio-2.0 upower-glib
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = sxn-power.c hours.c demo.c upower.c

sxn-power: $(SRC) power.h config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f sxn-power

.PHONY: clean
