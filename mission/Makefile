# devos-mission: Mission Control for both sessions, in Omarchy's style

PKGS    = x11 xcomposite xdamage xfixes xinerama cairo cairo-xlib pangocairo glib-2.0 libjpeg libwebp
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

devos-mission: devos-mission.c config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ devos-mission.c $(LDLIBS)

clean:
	rm -f devos-mission

.PHONY: clean
