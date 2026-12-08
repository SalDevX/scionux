# devos-network: Omarchy's network panel for the dwm session

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gio-2.0 libnm libqrencode
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = devos-network.c demo.c nm.c

devos-network: $(SRC) net.h config.h $(DEVOS)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f devos-network

.PHONY: clean
