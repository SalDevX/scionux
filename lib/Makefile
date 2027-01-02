# libscionux: linked statically into each of the session's programs.

PKGS    = x11 xext xinerama cairo cairo-xlib pangocairo gio-unix-2.0 librsvg-2.0 libjpeg libwebp wayland-client xkbcommon
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS)) -I.

# The Wayland protocols beyond the core one, generated from protocols/.
PROTO   = wlr-layer-shell-unstable-v1 xdg-shell cursor-shape-v1 tablet-unstable-v2 ext-session-lock-v1 \
          ext-foreign-toplevel-list-v1 ext-image-capture-source-v1 ext-image-copy-capture-v1 \
          wlr-output-management-unstable-v1 fractional-scale-v1 viewporter xdg-output-unstable-v1 alpha-modifier-v1
PROTOH  = $(PROTO:%=%-client-protocol.h)
PROTOO  = $(PROTO:%=%-protocol.o)

OBJ = theme.o app.o color.o draw.o x11.o icons.o widgets.o image.o wallpaper.o media.o models.o moon.o astro.o run.o wl.o $(PROTOO)

libscionux.a: $(OBJ)
	$(AR) rcs $@ $(OBJ)

$(OBJ): scionux.h
wl.o: $(PROTOH)

%-client-protocol.h: protocols/%.xml
	wayland-scanner client-header $< $@

%-protocol.c: protocols/%.xml
	wayland-scanner private-code $< $@

# Kept, so the library isn't rebuilt each time.
.SECONDARY: $(PROTO:%=%-protocol.c)

# For a program's Makefile: CFLAGS += $(SXN_CFLAGS), LDLIBS += $(SXN_LIBS).
# The library's own pkg-config packages go in the program's PKGS.

clean:
	rm -f libscionux.a $(OBJ) $(PROTOH) $(PROTO:%=%-protocol.c)

.PHONY: clean
