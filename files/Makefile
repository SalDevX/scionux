# sxn-fileshow: "show in folder" from other apps, opened in Folio

PKGS    = gio-2.0
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS))

sxn-fileshow: sxn-fileshow.c
	$(CC) $(CFLAGS) -o $@ sxn-fileshow.c $(LDLIBS)

clean:
	rm -f sxn-fileshow

.PHONY: clean
