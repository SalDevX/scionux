# scionux-session: build the session.
#   make            dwm and our programs (fetches dwm first if it's missing)
#   make dwl        the Wayland session: dwl and dwlb
#   make folio      Folio, the file manager
#   make ai         the local model runtimes (several minutes each here)
#   make fetch      clone everything in `upstream` that's missing
#   make clean      remove what make built
#   make install    add the sessions to the login screen (asks for sudo)

PROGRAMS = bar dock menu notify picker polkit osd lock mission network agents colab power audio bluetooth calendar display media elsewhen moon intro palette frame hold rain appearance apptheme files clip shot keys info appmenu
JOBS    ?= $(shell nproc)

all: dwm $(PROGRAMS)

# The library first, so programs built in parallel don't race to build it.
$(PROGRAMS): lib
	$(MAKE) -C $@

lib:
	$(MAKE) -C lib

dwm: dwm/Makefile
	$(MAKE) -C dwm

dwl: dwl/Makefile dwlb/Makefile
	$(MAKE) -C dwl
	$(MAKE) -C dwlb

folio: folio/CMakeLists.txt
	cmake -S folio -B folio/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
	cmake --build folio/build -j $(JOBS)

ai: llama.cpp/CMakeLists.txt whisper.cpp/CMakeLists.txt
	cmake -S llama.cpp -B llama.cpp/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGGML_NATIVE=ON -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_EXAMPLES=OFF
	cmake --build llama.cpp/build -j $(JOBS) --target llama-server llama-cli
	cmake -S whisper.cpp -B whisper.cpp/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGGML_NATIVE=ON -DWHISPER_BUILD_TESTS=OFF
	cmake --build whisper.cpp/build -j $(JOBS) --target whisper-cli

# A missing upstream folder is fetched on first use.
dwm/Makefile dwl/Makefile dwlb/Makefile folio/CMakeLists.txt llama.cpp/CMakeLists.txt whisper.cpp/CMakeLists.txt:
	tools/fetch-upstream $(patsubst %/,%,$(dir $@))

fetch:
	tools/fetch-upstream

install:
	sudo session/install.sh

clean:
	for p in $(PROGRAMS) lib; do $(MAKE) -C $$p clean; done
	[ ! -f dwm/Makefile ] || $(MAKE) -C dwm clean

.PHONY: all lib $(PROGRAMS) dwm dwl folio ai fetch install clean
