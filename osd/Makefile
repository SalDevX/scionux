# devos-osd: Omarchy's on-screen display for the dwm session

PKGS    = x11 xext xinerama cairo cairo-xlib pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm

devos-osd: devos-osd.c config.h
	$(CC) $(CFLAGS) -o $@ devos-osd.c $(LDLIBS)

clean:
	rm -f devos-osd

.PHONY: clean
