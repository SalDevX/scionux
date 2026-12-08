# devos-picker: Omarchy's image picker for the dwm session

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gthread-2.0 libjpeg libwebp
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm

devos-picker: devos-picker.c config.h
	$(CC) $(CFLAGS) -o $@ devos-picker.c $(LDLIBS)

clean:
	rm -f devos-picker

.PHONY: clean
