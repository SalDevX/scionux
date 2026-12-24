# sxn-rain: digital rain over the wallpaper, for the dwm session

PKGS    = x11 xext xfixes xrandr cairo cairo-xlib pangocairo libjpeg libwebp egl glesv2
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-rain: sxn-rain.c live.c live.h config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-rain.c live.c $(LDLIBS)

clean:
	rm -f sxn-rain

.PHONY: clean
