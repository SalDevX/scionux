# sxn-mission: Mission Control, for the dwm and dwl sessions

PKGS    = x11 xcomposite xdamage xfixes xinerama cairo cairo-xlib pangocairo glib-2.0 libjpeg libwebp
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-mission: sxn-mission.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-mission.c $(LDLIBS)

clean:
	rm -f sxn-mission

.PHONY: clean
