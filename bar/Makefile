# devos-bar: Omarchy's top bar for the dwm session

PKGS    = x11 cairo cairo-xlib pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS))
include ../lib/lib.mk

devos-bar: devos-bar.c config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ devos-bar.c $(LDLIBS)

clean:
	rm -f devos-bar

.PHONY: clean
