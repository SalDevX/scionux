# @NAME@: @DISPLAY@. `make` builds it, `make check` tests its logic,
# `make install` puts it in ~/.local, where the dock's app grid finds it.

PKGS     = x11 xext xinerama cairo cairo-xlib pangocairo
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS   = $(shell pkg-config --libs $(PKGS)) -lm
PREFIX  ?= $(HOME)/.local

# libdevos, the session's shared library (DevOS's lib/), linked in statically.
DEVOSLIB ?= @DEVOSLIB@
include $(DEVOSLIB)/lib.mk

@NAME@: @NAME@.c $(DEVOS)
	$(CC) $(CFLAGS) -o $@ @NAME@.c $(LDLIBS)

check: @NAME@
	./@NAME@ --check

install: @NAME@
	install -Dm755 @NAME@ $(DESTDIR)$(PREFIX)/bin/@NAME@
	install -Dm644 @NAME@.desktop $(DESTDIR)$(PREFIX)/share/applications/@NAME@.desktop

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/@NAME@ $(DESTDIR)$(PREFIX)/share/applications/@NAME@.desktop

clean:
	rm -f @NAME@

.PHONY: check install uninstall clean
