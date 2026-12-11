# sxn-audio: the audio panel

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 libpulse libpulse-mainloop-glib
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = sxn-audio.c model.c demo.c pulse.c

sxn-audio: $(SRC) audio.h config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f sxn-audio

.PHONY: clean
