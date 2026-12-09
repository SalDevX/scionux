# devos-osd: Omarchy's on-screen display, for the dwm and dwl sessions

PKGS    = x11 xext xinerama cairo cairo-xlib pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

devos-osd: devos-osd.c config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ devos-osd.c $(LDLIBS)

clean:
	rm -f devos-osd

.PHONY: clean
