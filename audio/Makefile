# devos-audio: Omarchy's audio panel for the dwm session

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 libpulse libpulse-mainloop-glib
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = devos-audio.c model.c demo.c pulse.c

devos-audio: $(SRC) audio.h config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f devos-audio

.PHONY: clean
