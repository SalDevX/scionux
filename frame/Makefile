# sxn-frame: moving colours round the focused window, for the dwm session

PKGS    = x11 xext xfixes cairo pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-frame: sxn-frame.c config.h $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-frame.c $(LDLIBS)

clean:
	rm -f sxn-frame

.PHONY: clean
