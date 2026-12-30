# sxn-appearance: Appearance, how the session looks in one window, for the dwm and dwl sessions

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gio-2.0 libjpeg libwebp
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = sxn-appearance.c preview.c parts.c dock.c bar.c

sxn-appearance: $(SRC) preview.h parts.h ../dock/config.h ../dock/look.h ../bar/config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f sxn-appearance

.PHONY: clean
