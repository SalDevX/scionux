# sxn-appmenu: the focused app's menu, and the registrar apps announce theirs to

PKGS    = x11 cairo cairo-xlib pangocairo gio-2.0 gio-unix-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-appmenu: sxn-appmenu.c menu.c registrar.c menu.h config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-appmenu.c menu.c registrar.c $(LDLIBS)

clean:
	rm -f sxn-appmenu

.PHONY: clean
