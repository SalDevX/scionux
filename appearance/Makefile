# sxn-appearance: Appearance, how the session looks in one window, for the dwm and dwl sessions

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gio-2.0 libjpeg libwebp
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-appearance: sxn-appearance.c preview.c preview.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-appearance.c preview.c $(LDLIBS)

clean:
	rm -f sxn-appearance

.PHONY: clean
