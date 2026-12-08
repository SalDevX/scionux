# Included by each program's Makefile after its PKGS, CFLAGS and LDLIBS:
# links libdevos and rebuilds it when its sources change. The program's
# target lists $(DEVOS) among its prerequisites.

DEVOSDIR := $(dir $(lastword $(MAKEFILE_LIST)))
DEVOS    := $(DEVOSDIR)libdevos.a $(DEVOSDIR)devos.h
CFLAGS   += -I$(DEVOSDIR)
LDLIBS   := $(DEVOSDIR)libdevos.a $(LDLIBS) $(shell pkg-config --libs x11 xext xinerama pangocairo) -lm

$(DEVOSDIR)libdevos.a: FORCE
	$(MAKE) -C $(DEVOSDIR)

FORCE:
.PHONY: FORCE
