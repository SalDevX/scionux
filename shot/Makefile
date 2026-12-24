# sxn-shot: a picture of a part of the screen, a long page or a colour from it

PKGS    = x11 xtst xinerama cairo cairo-xlib pangocairo libpng wayland-client xkbcommon
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter -Wno-unused-const-variable -I. $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS)) -lm
include ../lib/lib.mk

SRC   = sxn-shot.c x.c wayland.c
PROTO = wlr-virtual-pointer-unstable-v1

sxn-shot: $(SRC) shot.h stitch.h config.h stitch.o $(PROTO)-client-protocol.h $(PROTO)-protocol.c $(SXN)
	$(CC) $(CFLAGS) -o $@ $(SRC) stitch.o $(PROTO)-protocol.c $(LDLIBS)

# Its loops are the ones worth unrolling.
stitch.o: stitch.c stitch.h
	$(CC) $(CFLAGS) -O3 -c stitch.c

$(PROTO)-client-protocol.h: ../tools/wl-pointer/$(PROTO).xml
	wayland-scanner client-header $< $@

$(PROTO)-protocol.c: ../tools/wl-pointer/$(PROTO).xml
	wayland-scanner private-code $< $@

clean:
	rm -f sxn-shot stitch.o $(PROTO)-client-protocol.h $(PROTO)-protocol.c

.PHONY: clean
