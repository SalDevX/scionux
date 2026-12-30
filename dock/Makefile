# sxn-dock: the dock and app grid, for the dwm and dwl sessions

PKGS    = x11 xfixes xcomposite xdamage xrender cairo cairo-xlib librsvg-2.0 pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

all: sxn-dock

sxn-dock: sxn-dock.c config.h look.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-dock.c $(LDLIBS)

clean:
	rm -f sxn-dock

.PHONY: all clean
