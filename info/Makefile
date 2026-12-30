# sxn-info: System Info, in a terminal

CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_GNU_SOURCE -Wall -Wextra
LDLIBS  = -lm

sxn-info: sxn-info.c ../brand/mark.h
	$(CC) $(CFLAGS) -o $@ sxn-info.c $(LDLIBS)

clean:
	rm -f sxn-info

.PHONY: clean
