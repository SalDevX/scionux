# devos-power: Omarchy's power panel for the dwm session

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gio-2.0 upower-glib
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = devos-power.c hours.c demo.c upower.c

devos-power: $(SRC) power.h config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f devos-power

.PHONY: clean
