# Build the mochitls native plugin.
# ENGINE_INC must hold mbjs.h + mbjs_runtime.h (no absolute host paths).
ENGINE_INC ?= ../libmochiberry
TARGET ?= mochi_modules/lib/mochitls_x86_64.dll
LIBS ?= -lsecur32 -lcrypt32 -lws2_32

.PHONY: build clean

build:
	gcc -shared -O2 -o $(TARGET) mochi_modules/src/mochitls.c \
	  -I$(ENGINE_INC) -Imochi_modules/include $(LIBS)

clean:
	rm -f mochi_modules/lib/*.dll mochi_modules/lib/*.so mochi_modules/lib/*.dylib
