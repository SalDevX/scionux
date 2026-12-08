# devos-display: Omarchy's display panel for the dwm session

PKGS    = x11 xrandr cairo cairo-xlib pangocairo glib-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = devos-display.c model.c xrr.c demo.c

devos-display: $(SRC) disp.h config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f devos-display

.PHONY: clean
