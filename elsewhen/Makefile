# devos-elsewhen: Elsewhen, the world clock (by Jason Fried)

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gio-2.0 json-glib-1.0 libjpeg libwebp
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -D_DEFAULT_SOURCE -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = devos-elsewhen.c model.c sky.c fetch.c

devos-elsewhen: $(SRC) elsewhen.h greetings.h config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f devos-elsewhen

.PHONY: clean
