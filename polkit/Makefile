# devos-polkit: Omarchy's polkit dialog for the dwm session

PKGS    = x11 xinerama cairo cairo-xlib pangocairo polkit-agent-1 gio-unix-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm

devos-polkit: devos-polkit.c config.h
	$(CC) $(CFLAGS) -o $@ devos-polkit.c $(LDLIBS)

clean:
	rm -f devos-polkit

.PHONY: clean
