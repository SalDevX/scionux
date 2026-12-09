# Included by each program's Makefile after its PKGS, CFLAGS and LDLIBS:
# links libdevos and rebuilds it when its sources change. The program's
# target lists $(DEVOS) among its prerequisites.

DEVOSDIR := $(dir $(lastword $(MAKEFILE_LIST)))
DEVOS    := $(DEVOSDIR)libdevos.a $(DEVOSDIR)devos.h
CFLAGS   += -I$(DEVOSDIR)
LDLIBS   := $(DEVOSDIR)libdevos.a $(LDLIBS) $(shell pkg-config --libs x11 xext xinerama pangocairo wayland-client xkbcommon) -lm

$(DEVOSDIR)libdevos.a: FORCE
	$(MAKE) -C $(DEVOSDIR)

FORCE:
.PHONY: FORCE

# The rules above aren't the program's goal: let make pick the program's
# first target as the default, as if this file weren't included.
.DEFAULT_GOAL :=
