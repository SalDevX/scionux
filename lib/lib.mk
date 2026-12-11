# Included by each program's Makefile after its PKGS, CFLAGS and LDLIBS:
# links libscionux and rebuilds it when its sources change. The program's
# target lists $(SXN) among its prerequisites.

SXNDIR := $(dir $(lastword $(MAKEFILE_LIST)))
SXN    := $(SXNDIR)libscionux.a $(SXNDIR)scionux.h
CFLAGS   += -I$(SXNDIR)
LDLIBS   := $(SXNDIR)libscionux.a $(LDLIBS) $(shell pkg-config --libs x11 xext xinerama pangocairo wayland-client xkbcommon) -lm

$(SXNDIR)libscionux.a: FORCE
	$(MAKE) -C $(SXNDIR)

FORCE:
.PHONY: FORCE

# The rules above aren't the program's goal: let make pick the program's
# first target as the default, as if this file weren't included.
.DEFAULT_GOAL :=
