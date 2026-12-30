# sxn-hold: moving colours round the focused window, for the dwm session

PKGS    = x11 xext xfixes xcomposite cairo pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-hold: sxn-hold.c $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-hold.c $(LDLIBS)

clean:
	rm -f sxn-hold

.PHONY: clean
