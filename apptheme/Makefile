# sxn-xsettings: tells X apps which GTK theme to use, for the dwm session

PKGS    = x11
CFLAGS  ?= -O2
CFLAGS  += -std=gnu99 -Wall -Wextra $(shell pkg-config --cflags $(PKGS))
LDLIBS  = $(shell pkg-config --libs $(PKGS))

sxn-xsettings: sxn-xsettings.c
	$(CC) $(CFLAGS) -o $@ sxn-xsettings.c $(LDLIBS)

clean:
	rm -f sxn-xsettings

.PHONY: clean
