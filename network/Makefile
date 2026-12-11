# sxn-network: the network panel

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gio-2.0 libnm libqrencode
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = sxn-network.c demo.c nm.c

sxn-network: $(SRC) net.h config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f sxn-network

.PHONY: clean
