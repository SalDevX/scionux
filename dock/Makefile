# devos-dock: the dock and app grid, for the dwm and dwl sessions, and its
# settings panel

PKGS    = x11 cairo cairo-xlib librsvg-2.0 pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

PANELPKGS = x11 cairo cairo-xlib pangocairo glib-2.0

all: devos-dock devos-dock-settings

devos-dock: devos-dock.c config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ devos-dock.c $(LDLIBS)

devos-dock-settings: devos-dock-settings.c config.h $(DEVOS)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE $(shell pkg-config --cflags $(PANELPKGS)) -o $@ devos-dock-settings.c \
		$(LDLIBS) $(shell pkg-config --libs $(PANELPKGS))

clean:
	rm -f devos-dock devos-dock-settings

.PHONY: all clean
