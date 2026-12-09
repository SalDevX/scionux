# wl-pointer: a test pointer for a headless dwl (see wl-pointer.c)

PKGS   = wayland-client
CFLAGS ?= -O2
CFLAGS += -std=gnu99 -Wall -Wextra -Wno-unused-parameter -I. $(shell pkg-config --cflags $(PKGS))
PROTO  = wlr-virtual-pointer-unstable-v1

wl-pointer: wl-pointer.c $(PROTO)-client-protocol.h $(PROTO)-protocol.c
	$(CC) $(CFLAGS) -o $@ wl-pointer.c $(PROTO)-protocol.c $(shell pkg-config --libs $(PKGS))

$(PROTO)-client-protocol.h: $(PROTO).xml
	wayland-scanner client-header $< $@

$(PROTO)-protocol.c: $(PROTO).xml
	wayland-scanner private-code $< $@

clean:
	rm -f wl-pointer $(PROTO)-client-protocol.h $(PROTO)-protocol.c

.PHONY: clean
