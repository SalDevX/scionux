# sxn-palette: a theme's colours from a picture, for sxn-theme

PKGS    = cairo pangocairo libjpeg libwebp
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

sxn-palette: sxn-palette.c $(SXN)
	$(CC) $(CFLAGS) -o $@ sxn-palette.c $(LDLIBS)

clean:
	rm -f sxn-palette

.PHONY: clean
