CC32 ?= i686-w64-mingw32-gcc
CC64 ?= x86_64-w64-mingw32-gcc
CFLAGS = -O2 -Wall -Wextra -shared -s -I../source

all: build/x32/d3d9.dll build/x64/d3d9.dll

build/x32/d3d9.dll: d3d9_deko3d.c d3d9.def ../source/deko3d_unixlib.h
	mkdir -p build/x32
	$(CC32) $(CFLAGS) -Wl,--kill-at -Wl,--enable-stdcall-fixup -o $@ d3d9_deko3d.c d3d9.def -luuid

build/x64/d3d9.dll: d3d9_deko3d.c d3d9.def ../source/deko3d_unixlib.h
	mkdir -p build/x64
	$(CC64) $(CFLAGS) -o $@ d3d9_deko3d.c d3d9.def -luuid

clean:
	rm -rf build

.PHONY: all clean
