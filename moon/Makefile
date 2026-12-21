# sxn-moon: the Moon, where it is and how it looks, at any time (C++20 on
# libscionux). `make check` tests the astronomy and the keys.

PKGS      = x11 cairo cairo-xlib pangocairo json-glib-1.0 libpng libwebp libjpeg
CXXFLAGS ?= -O2
CXXFLAGS += -std=c++20 -pthread -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags $(PKGS))
LDLIBS    = $(shell pkg-config --libs $(PKGS)) -lm -pthread
include ../lib/lib.mk
CXXFLAGS += -I$(SXNDIR)

SRC = sxn-moon.cpp sky.cpp view.cpp face.cpp
HDR = config.hpp sky.hpp view.hpp face.hpp

sxn-moon: $(SRC) $(HDR) $(SXN)
	$(CXX) $(CXXFLAGS) -o $@ $(SRC) $(LDLIBS)

check: sxn-moon
	./sxn-moon --check

clean:
	rm -f sxn-moon

.PHONY: check clean
