# sxn-bar: the top bar, for the dwm and dwl sessions, and its settings panel

PKGS    = x11 cairo cairo-xlib pangocairo gio-2.0 gio-unix-2.0 librsvg-2.0 libjpeg libwebp
CFLAGS  ?= -O2
CFLAGS  += -I../brand -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS))
include ../lib/lib.mk

all: sxn-bar sxn-bar-settings

sxn-bar: sxn-bar.c sni.c sni.h config.h ../brand/mark.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-bar.c sni.c $(LDLIBS)

sxn-bar-settings: sxn-bar-settings.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-bar-settings.c $(LDLIBS)

clean:
	rm -f sxn-bar sxn-bar-settings

.PHONY: all clean
