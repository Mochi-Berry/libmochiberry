# Build mochinode_net native plugin. ENGINE_INC must hold mbjs.h + mbjs_runtime.h.
ENGINE_INC ?= ../libmochiberry
TARGET ?= mochi_modules/lib/mochinode_net_x86_64.dll

.PHONY: build clean

build:
	gcc -shared -O2 -o $(TARGET) mochi_modules/src/mochinode_net.c -I$(ENGINE_INC) -Imochi_modules/include -lws2_32

clean:
	rm -f mochi_modules/lib/*.dll mochi_modules/lib/*.so mochi_modules/lib/*.dylib
