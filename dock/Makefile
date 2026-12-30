# sxn-dock: the dock and app grid, for the dwm and dwl sessions, and its
# settings panel

PKGS    = x11 xfixes xcomposite xdamage xrender cairo cairo-xlib librsvg-2.0 pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

PANELPKGS = x11 cairo cairo-xlib pangocairo glib-2.0 libjpeg libwebp

all: sxn-dock sxn-dock-settings

sxn-dock: sxn-dock.c config.h look.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-dock.c $(LDLIBS)

sxn-dock-settings: sxn-dock-settings.c config.h look.h $(SXN)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE $(shell pkg-config --cflags $(PANELPKGS)) -o $@ sxn-dock-settings.c \
		$(LDLIBS) $(shell pkg-config --libs $(PANELPKGS))

clean:
	rm -f sxn-dock sxn-dock-settings

.PHONY: all clean
