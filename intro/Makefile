# sxn-intro: the animated welcome at a user's first login, for Xfce and dwm

PKGS    = x11 xext xinerama cairo cairo-xlib pangocairo libjpeg libwebp
SRC     = sxn-intro.c stage.c tour.c
CFLAGS  ?= -O2
CFLAGS  += -I../brand -std=c99 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-intro: $(SRC) stage.h ../brand/mark.h $(SXN)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

# The logo's outlines, from what draws the logo; run by hand when it changes.
mark:
	../tools/logo --header > ../brand/mark.h

clean:
	rm -f sxn-intro

.PHONY: clean mark
