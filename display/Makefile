# sxn-display: the display panel

PKGS    = x11 xrandr cairo cairo-xlib pangocairo glib-2.0 libjpeg libwebp
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = sxn-display.c model.c backlight.c xrr.c wlr.c demo.c wallpaper.c night.c

sxn-display: $(SRC) disp.h config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f sxn-display

.PHONY: clean
