# sxn-osd: the on-screen display, for the dwm and dwl sessions

PKGS    = x11 xext xinerama cairo cairo-xlib pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-osd: sxn-osd.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-osd.c $(LDLIBS)

clean:
	rm -f sxn-osd

.PHONY: clean
