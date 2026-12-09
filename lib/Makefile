# libdevos: linked statically into each of the session's programs.

PKGS    = x11 xext xinerama cairo pangocairo librsvg-2.0 libjpeg libwebp
CFLAGS  ?= -O2
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))

OBJ = theme.o draw.o x11.o icons.o widgets.o image.o media.o

libdevos.a: $(OBJ)
	$(AR) rcs $@ $(OBJ)

$(OBJ): devos.h

# For a program's Makefile: CFLAGS += $(DEVOS_CFLAGS), LDLIBS += $(DEVOS_LIBS).
# The library's own pkg-config packages go in the program's PKGS.

clean:
	rm -f libdevos.a $(OBJ)

.PHONY: clean
