# sxn-copy: a file on X's clipboard

PKGS    = x11
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS))

sxn-copy: sxn-copy.c
	$(CC) $(CFLAGS) -o $@ sxn-copy.c $(LDLIBS)

clean:
	rm -f sxn-copy

.PHONY: clean
