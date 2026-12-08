# devos-dock: Omarchy's dock for the dwm session

PKGS    = x11 cairo cairo-xlib librsvg-2.0 pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm

devos-dock: devos-dock.c config.h
	$(CC) $(CFLAGS) -o $@ devos-dock.c $(LDLIBS)

clean:
	rm -f devos-dock

.PHONY: clean
