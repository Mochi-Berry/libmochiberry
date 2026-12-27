ENGINE_INC ?= E:/bcf/mochiberry
ARCH ?= x86_64
TARGET ?= mochi_modules/lib/mochiyuva_$(ARCH).dll

.PHONY: all build clean

all: build

build:
	gcc -shared -O2 -std=gnu11 -o $(TARGET) mochi_modules/src/mochiyuva.c -I$(ENGINE_INC) -Inative -Imochi_modules/include

clean:
	rm -f mochi_modules/lib/mochiyuva_*.dll mochi_modules/lib/mochiyuva_*.so
