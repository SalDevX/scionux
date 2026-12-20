# sxn-colab: the Colab panel

PKGS    = x11 cairo cairo-xlib pangocairo glib-2.0 gio-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC = sxn-colab.c models.c demo.c

sxn-colab: $(SRC) colab.h config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f sxn-colab

.PHONY: clean
