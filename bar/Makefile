# devos-bar: Omarchy's top bar, for the dwm and dwl sessions

PKGS    = x11 cairo cairo-xlib pangocairo gio-2.0 gio-unix-2.0 librsvg-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS))
include ../lib/lib.mk

devos-bar: devos-bar.c sni.c sni.h config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ devos-bar.c sni.c $(LDLIBS)

clean:
	rm -f devos-bar

.PHONY: clean
