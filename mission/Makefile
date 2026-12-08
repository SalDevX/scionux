# devos-mission: Mission Control for the dwm session, in Omarchy's style

PKGS    = x11 xcomposite xdamage xfixes xinerama cairo cairo-xlib pangocairo glib-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm

devos-mission: devos-mission.c config.h
	$(CC) $(CFLAGS) -o $@ devos-mission.c $(LDLIBS)

clean:
	rm -f devos-mission

.PHONY: clean
