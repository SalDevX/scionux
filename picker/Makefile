# sxn-picker: the image picker, for the dwm and dwl sessions

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gthread-2.0 libjpeg libwebp
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-picker: sxn-picker.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-picker.c $(LDLIBS)

clean:
	rm -f sxn-picker

.PHONY: clean
