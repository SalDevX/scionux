# devos-bluetooth: Omarchy's Bluetooth panel for the dwm session

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gio-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = devos-bluetooth.c demo.c bluez.c

devos-bluetooth: $(SRC) bt.h config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f devos-bluetooth

.PHONY: clean
