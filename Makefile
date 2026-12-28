#
# mbjs Javascript Engine
#
# Copyright (c) 2017-2026 Fabrice Bellard
# Copyright (c) 2017-2024 Charlie Gordon
# Copyright (c) 2023-2026 Ben Noordhuis
# Copyright (c) 2023-2026 Saúl Ibarra Corretgé
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
# THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
# THE SOFTWARE.

# make mbjsc / mbjs-libc do not go through CMake, so give CC a default here.
#
# `CC ?= gcc` does NOT work: make predefines CC with origin `default`, and ?=
# only assigns when the variable is undefined. The predefined value is `cc`,
# which is not on PATH on Windows/msys, so every target in this file died with
# "cc: command not found". Override only the built-in default; a value that
# came from the environment or from 'make CC=clang mbjsc' still wins.
ifeq ($(origin CC),default)
CC := gcc
endif

# Remaining CMake parity for the hand-rolled targets.
#
# This file had no global CFLAGS at all - only jscheck/ctest carried their own -
# so the mbjsc/mbjs recipes invoked the compiler with no -I, no -std and no
# _GNU_SOURCE. That surfaced as "fatal error: mbjs-turboj.h: No such file or
# directory": mbjs-turboj.c here is a one-line shim that #includes
# ../../mochijitty/src/mbjs-turboj.c, and that file #includes "mbjs-turboj.h"
# which only exists in THIS directory. -I. is what makes the shim resolve.
MOCHIJITTY_DIR ?= ../../mochijitty
CFLAGS ?= -std=c11 -O2 -Wall -D_GNU_SOURCE -I. -I$(MOCHIJITTY_DIR)/include

BUILD_DIR=build
BUILD_TYPE?=Release
INSTALL_PREFIX?=/usr/local

MBJS=$(BUILD_DIR)/mbjs
MBJSC=$(BUILD_DIR)/mbjsc
RUN262=$(BUILD_DIR)/run-test262

JOBS?=$(shell getconf _NPROCESSORS_ONLN)
ifeq ($(JOBS),)
JOBS := $(shell sysctl -n hw.ncpu)
endif
ifeq ($(JOBS),)
JOBS := $(shell nproc)
endif
ifeq ($(JOBS),)
JOBS := 4
endif

all: $(MBJS)

amalgam: TEMP := $(shell mktemp -d)
amalgam: $(MBJS)
	$(MBJS) amalgam.js $(TEMP)/mbjs-amalgam.c
	cp mbjs.h mbjs-version.h mbjs-libc.h $(TEMP)
	cd $(TEMP) && zip -9 mbjs-amalgam.zip mbjs-amalgam.c mbjs.h mbjs-version.h mbjs-libc.h
	cp $(TEMP)/mbjs-amalgam.zip $(BUILD_DIR)
	cd $(TEMP) && $(RM) mbjs-amalgam.zip mbjs-amalgam.c mbjs.h mbjs-libc.h
	$(RM) -d $(TEMP)

fuzz:
	clang -g -O1 -fsanitize=address,undefined,fuzzer -o fuzz fuzz.c
	./fuzz

# The CMake cache file (not just the directory) is the real prerequisite: the
# mbjs/mbjsc targets `mkdir -p build` for windres icon objects, which used to
# leave an empty build/ that made `make` skip cmake configure and fail with
# "could not load cache".
$(BUILD_DIR)/CMakeCache.txt:
	cmake -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) -DCMAKE_INSTALL_PREFIX=$(INSTALL_PREFIX)

$(MBJS): $(BUILD_DIR)/CMakeCache.txt
	cmake --build $(BUILD_DIR) -j $(JOBS)

$(MBJSC): $(BUILD_DIR)/CMakeCache.txt
	cmake --build $(BUILD_DIR) --target mbjsc -j $(JOBS)

install: $(MBJS) $(MBJSC)
	cmake --build $(BUILD_DIR) --target install

clean:
	cmake --build $(BUILD_DIR) --target clean

codegen: $(MBJSC) $(MBJS)
	$(MBJSC) -ss -o gen/repl.c -m repl.js
	$(MBJSC) -b -ss -m -o gen/standalone.mbc standalone.js
	$(MBJS) scripts/emit_standalone_c.js
	$(MBJSC) -e -o gen/function_source.c tests/function_source.js
	$(MBJSC) -e -o gen/hello.c examples/hello.js
	$(MBJSC) -e -o gen/hello_module.c -m examples/hello_module.js
	$(MBJSC) -e -o gen/test_fib.c -m examples/test_fib.js
	$(MBJSC) -C -ss -o builtin-array-fromasync.h builtin-array-fromasync.js
	$(MBJSC) -C -ss -o builtin-iterator-zip.h builtin-iterator-zip.js
	$(MBJSC) -C -ss -o builtin-iterator-zip-keyed.h builtin-iterator-zip-keyed.js
	$(MBJSC) -C -ss -o builtin-async-iterator.h builtin-async-iterator.js

debug:
	BUILD_TYPE=Debug $(MAKE)

distclean:
	@rm -rf $(BUILD_DIR)

stats: $(MBJS)
	$(MBJS) -qd

jscheck: CFLAGS=-I. -D_GNU_SOURCE -DMBJS_CHECK_JSVALUE -Wall -Werror -fsyntax-only -c -o /dev/null
jscheck:
	$(CC) $(CFLAGS) tests/api-test.c
	$(CC) $(CFLAGS) tests/ctest.c
	$(CC) $(CFLAGS) fuzz.c
	$(CC) $(CFLAGS) gen/function_source.c
	$(CC) $(CFLAGS) gen/hello.c
	$(CC) $(CFLAGS) gen/hello_module.c
	$(CC) $(CFLAGS) gen/repl.c
	$(CC) $(CFLAGS) gen/standalone.c
	$(CC) $(CFLAGS) gen/test_fib.c
	$(CC) $(CFLAGS) mbjs.c
	$(CC) $(CFLAGS) mbjs-cli.c
	$(CC) $(CFLAGS) mbjsc.c
	$(CC) $(CFLAGS) mbjs-libc.c
	$(CC) $(CFLAGS) tests/run-test262.c

# The bytecode compiler (mbjsc), with the C99 mascot embedded as its
# Windows icon.  The icon is a Windows-only concern, so when windres is not on
# PATH we still build mbjsc.exe without it rather than refusing the build.
# (not $(BUILD_DIR): that target runs the CMake configure, which fails on this
# tree; 'mkdir -p $(BUILD_DIR)' below creates the directory we actually need.)
#
# The engine sources are the same list CMakeLists.txt passes to add_library
# (mbjs_sources), plus the libc front end that CMake attaches through
# add_mbjs_libc_if_needed().  Two of the sources CMake names - mbjs-mem.c and
# mbjs-mulch.c - are NOT tracked in this repo (they come from the split build),
# and CMakeLists.txt already drops them at configure time.  This Makefile used
# to list them unconditionally, so a plain `make` died on
# "No rule to make target 'mbjs-mem.c'" on any fresh clone.
#
# mbjs_engine_src below applies the same filter: every candidate that exists is
# kept, every candidate that does not is reported once and skipped.  Nothing in
# mbjs.c / mbjs-jit.c / mbjs-llvm.c / mbjs-cli.c references a symbol from the
# two absent TUs (checked with grep -cE 'mbjs_mulch|mbjs_mem_'), so dropping
# them is a complete link, not a partial one.

MBJS_ENGINE_CANDIDATES = dtoa.c libregexp.c libunicode.c mbjs.c \
                         mbjs-mem.c mbjs-jit.c mbjs-turboj.c mbjs-llvm.c \
                         mbjs-mulch.c mbjs-superset.c mbts.c mbjs-opt.c \
                         mbjs-libc.c mb-lli.c mb-lli-cp.c mb-lli-mbjs.c \
                         mbjs-mochijitty.c \
                         $(MOCHIJITTY_DIR)/src/mbcd.c \
                         $(MOCHIJITTY_DIR)/src/mj_slice.c \
                         $(MOCHIJITTY_DIR)/src/mj_emit_c99.c \
                         $(MOCHIJITTY_DIR)/src/mj_load.c \
                         $(MOCHIJITTY_DIR)/src/mj_cache.c \
                         $(MOCHIJITTY_DIR)/src/mj_engine.c \
                         $(MOCHIJITTY_DIR)/src/mj_llvm.c

MBJS_ENGINE_SRC = $(foreach f,$(MBJS_ENGINE_CANDIDATES),$(if $(wildcard $(f)),$(f)))
MBJS_ENGINE_MISSING = $(filter-out $(MBJS_ENGINE_SRC),$(MBJS_ENGINE_CANDIDATES))

# libmochiberry bridges fused into the engine (dynalib + net + sqlite), the
# same layer CMakeLists.txt appends when mochinode_fused.h is present.
# Without these the Makefile build has no mbjs:mochinode_* modules and no
# global dynalib() bridge. Multiplatform: Winsock2 on Windows, POSIX
# sockets on Linux/macOS (PR #5 gated this Windows-only before the port).
MOCHINODE_DIR = mochi_modules/libmochiberry
MOCHINODE_CANDIDATES = $(MOCHINODE_DIR)/mochinode/mochinode_dynalib.c \
                       $(MOCHINODE_DIR)/mochinode/mochinode_net.c \
                       $(MOCHINODE_DIR)/mochinode/mochinode_sqlite.c \
                       $(MOCHINODE_DIR)/mochinode/mochinode_mochiaddon.c \
                       $(MOCHINODE_DIR)/libdynalib/dynalib.c \
                       $(MOCHINODE_DIR)/libdynalib/dynalib_abi.c \
                       $(MOCHINODE_DIR)/libdynalib/dynalib_trampoline.c \
                       $(MOCHINODE_DIR)/libdynalib/mochi_ffi.c \
                       $(MOCHINODE_DIR)/libdynalib/mochi_loader.c
MOCHINODE_SRC = $(foreach f,$(MOCHINODE_CANDIDATES),$(if $(wildcard $(f)),$(f)))
ifeq ($(wildcard $(MOCHINODE_DIR)/mochinode/mochinode_fused.h),)
MOCHINODE_DEFS =
MOCHINODE_LIBS =
else
MOCHINODE_DEFS = -DMBJS_BUILD_MOCHINODE -DMBJS_RUNTIME_EMBEDDED -I$(MOCHINODE_DIR)/mochinode -I$(MOCHINODE_DIR)/libdynalib
MOCHINODE_LIBS = $(if $(filter Windows_NT,$(OS)),-lws2_32)
MBJS_ENGINE_SRC += $(MOCHINODE_SRC)
endif

# mochiossil OpenSSL crypto + mochitls TLS transport, fused only when
# libssl/libcrypto are discoverable.
MOCHIOSSL_SRC = mochi_modules/mochiossil/mochi_modules/src/mochiossil.c \
                mochi_modules/mochitls/mochi_modules/src/mochitls.c
ifeq ($(shell pkg-config --exists libssl libcrypto 2>/dev/null && echo yes),yes)
MOCHINODE_DEFS += -DMBJS_BUILD_MOCHIOSSL -DMBJS_RUNTIME_EMBEDDED -Imochi_modules/libmochiberry/mochinode -Imochi_modules/mochiossil/mochi_modules/include -Imochi_modules/mochitls/mochi_modules/include $(shell pkg-config --cflags libssl libcrypto)
MOCHINODE_LIBS += $(shell pkg-config --libs libssl libcrypto)
MBJS_ENGINE_SRC += $(MOCHIOSSL_SRC)
endif

# Native modules (mochinode_dynalib.dll and other plugins) resolve MBJS_*
# symbols from the host image; PE needs -Wl,--export-all-symbols to mirror
# CMake's WINDOWS_EXPORT_ALL_SYMBOLS on mbjs_exe.
ifeq ($(OS),Windows_NT)
MBJS_EXPORT_LDFLAGS = -Wl,--export-all-symbols -Wl,--stack,33554432
else
MBJS_EXPORT_LDFLAGS =
endif

# CMake's mbjsc target is mbjsc.c PLUS the five split TUs below; leaving them
# out left namelist_add / get_c_name / jsc_module_loader / compile_file
# undefined at link time.
MBJSC_SRC = mbjsc.c mbjsc-module.c mbjsc-namelist.c mbjsc-compile.c \
            mbjsc-emit.c mbjsc-pseudo.c mbcc.c

mbjsc_src_check:
	@if [ -n "$(MBJS_ENGINE_MISSING)" ]; then \
	  echo "  note: engine sources not in this repo, skipping: $(MBJS_ENGINE_MISSING)"; \
	fi

mbjsc: mbjsc_src_check $(MBJSC_SRC) $(MBJS_ENGINE_SRC) mbjsc.ico mbjsc.rc
	@if command -v windres >/dev/null 2>&1; then \
	  mkdir -p $(BUILD_DIR) && \
	  echo "  windres mbjsc.rc -> $(BUILD_DIR)/mbjsc-icon.o"; \
	  windres -i mbjsc.rc -o $(BUILD_DIR)/mbjsc-icon.o && \
	  $(CC) $(CFLAGS) $(MOCHINODE_DEFS) -o mbjsc.exe $(MBJSC_SRC) $(MBJS_ENGINE_SRC) $(BUILD_DIR)/mbjsc-icon.o -lm $(MOCHINODE_LIBS); \
	else \
	  echo "  (no windres: mbjsc.exe built without the embedded icon)"; \
	  $(CC) $(CFLAGS) $(MOCHINODE_DEFS) -o mbjsc.exe $(MBJSC_SRC) $(MBJS_ENGINE_SRC) -lm $(MOCHINODE_LIBS); \
	fi

# The engine CLI ('mbjs' executable, i.e. mbjs.exe) gets its own MochiBerry
# logo (mbjs.ico) and version info (mbjs.rc); mbjsc uses the C99 mascot.
# Sources are CMake's mbjs_exe target (OUTPUT_NAME "mbjs").
MBJS_CLI_SRC = mbjs-repl.c gen/standalone.c mbjs-cli.c

mbjs: mbjsc_src_check $(MBJS_CLI_SRC) $(MBJS_ENGINE_SRC) mbjs.ico mbjs.rc
	@if command -v windres >/dev/null 2>&1; then \
	  mkdir -p $(BUILD_DIR) && \
	  echo "  windres mbjs.rc -> $(BUILD_DIR)/mbjs-icon.o"; \
	  windres -i mbjs.rc -o $(BUILD_DIR)/mbjs-icon.o && \
	  $(CC) $(CFLAGS) $(MOCHINODE_DEFS) -o mbjs.exe $(MBJS_CLI_SRC) $(MBJS_ENGINE_SRC) $(BUILD_DIR)/mbjs-icon.o $(MBJS_EXPORT_LDFLAGS) -lm $(MOCHINODE_LIBS); \
	else \
	  echo "  (no windres: mbjs.exe built without the embedded icon)"; \
	  $(CC) $(CFLAGS) $(MOCHINODE_DEFS) -o mbjs.exe $(MBJS_CLI_SRC) $(MBJS_ENGINE_SRC) $(MBJS_EXPORT_LDFLAGS) -lm $(MOCHINODE_LIBS); \
	fi

# MochiVM ('mbvm'): the .mbc bytecode runner. Reads .mbc images only; the
# engine sources plus mbvm.c (arena runtime, JIT/AOT modes, isolated or
# shared runtime).
mbvm: mbjsc_src_check mbvm.c mbcc.c $(MBJS_ENGINE_SRC)
	$(CC) $(CFLAGS) $(MOCHINODE_DEFS) -o mbvm.exe mbvm.c mbcc.c $(MBJS_ENGINE_SRC) -lm $(MOCHINODE_LIBS)

# .mbcc (MochiBerry Compiled Code) + mbvm (.mbc-only runner) checks.
mbcc-test:
	sh tests/test_mbcc_mbvm.sh

# Same suite plus the slow engine-AOT build (mbvm --emit-mbcc --engine).
mbcc-engine-test:
	MBCC_TEST_ENGINE=1 sh tests/test_mbcc_mbvm.sh

# Verify every version-bearing file (rc/meson/json/BENCH_MATRIX) matches
# mbjs-version.h; fails when a file is stuck on an old release.
version-check:
	sh scripts/check-version.sh

# MochiLLI: the low-level interpreter (Tier 0). It is an internal part of the
# engine, not a plugin - see mb-lli.h. This target builds and runs its
# correctness + dispatch benchmark standalone so the module can be verified
# without a full engine build.
# -O2 explicitly: this Makefile leaves CFLAGS empty by default, and an
# unoptimised build runs the dispatch benchmark ~5x slower - the number would
# be measuring the absence of -O2, not the interpreter.
lli: mb-lli.c mb-lli-cp.c tests/mb-lli-test.c mb-lli.h
	$(CC) -I. -std=gnu11 -O2 -Wall -Wextra $(CFLAGS) -o $(BUILD_DIR)/lli_test \
	      tests/mb-lli-test.c mb-lli.c mb-lli-cp.c -lm
	./$(BUILD_DIR)/lli_test

# effectively .PHONY because it doesn't generate output
ctest: CFLAGS=-I. -std=c11 -fsyntax-only -Wall -Wextra -Werror -pedantic
ctest: tests/ctest.c mbjs.h
	$(CC) $(CFLAGS) -DMBJS_NAN_BOXING=0 $<
	$(CC) $(CFLAGS) -DMBJS_NAN_BOXING=1 $<

# effectively .PHONY because it doesn't generate output
cxxtest: CXXFLAGS=-I. -std=c++11 -fsyntax-only -Wall -Wextra -Werror -pedantic
cxxtest: tests/cxxtest.cc mbjs.h
	$(CXX) $(CXXFLAGS) -DMBJS_NAN_BOXING=0 $<
	$(CXX) $(CXXFLAGS) -DMBJS_NAN_BOXING=1 $<

test: $(MBJS)
	$(RUN262) -c tests.conf

test262: $(MBJS)
	$(RUN262) -m -c test262.conf -a

test262-fast: $(MBJS)
	$(RUN262) -m -c test262.conf -c test262-fast.conf -a

test262-update: $(MBJS)
	$(RUN262) -u -c test262.conf -a -t 1

test262-check: $(MBJS)
	$(RUN262) -m -c test262.conf -E -a

# Harness-based test262 run (tools/t262/run.js). Unlike the targets above, every
# test runs in its own mbjs process with a timeout, results are written as JSON
# lines, and expectations live in tools/t262/xfail.txt. Does not build anything:
# point T262_MBJS at the binary you want measured.
T262_MBJS?=build_manual/mbjs.exe
t262:
	node tools/t262/run.js --mbjs $(T262_MBJS) $(T262_ARGS)

.PHONY: t262

purify:
	sh scripts/purify.sh --check

purify-fix:
	sh scripts/purify.sh --fix

purity-test: purify

patchtest: $(MBJS)
	$(MBJS) -m tests/test_patches.js

# Host semantics: Error printing (console/REPL), event loop, unhandled
# rejections and the network-less fetch stub.
hosttest: $(MBJS)
	sh tests/run_host_semantics.sh

# TGPM (Takegawa package manager): native launcher + JS regression tests.
takegawa: $(BUILD_DIR)
	cmake --build $(BUILD_DIR) --target takegawa -j $(JOBS)

takegawatest: $(MBJS)
	$(MBJS) -m tests/test_takegawa.js

# V8-syntax parity battery: modern syntax + runtime surface vs V8/Node.
v8test: $(MBJS)
	$(MBJS) -m tests/test_v8syntax.js

memtest: $(BUILD_DIR)
	cmake --build $(BUILD_DIR) --target test-mem -j $(JOBS)
	$(BUILD_DIR)/test-mem

jittest: $(BUILD_DIR) libmochiberry
	cmake --build $(BUILD_DIR) --target test-jit test-turboj -j $(JOBS)
	$(BUILD_DIR)/test-jit
	$(BUILD_DIR)/test-turboj

libmochiberry:
	sh scripts/build-libmochiberry.sh

# AOT: compile the demo app to a native executable (Bun/Clang style)
native: libmochiberry
	sh scripts/build-native.sh examples/app_mochiberry.js dist/mochiberry-native --static

nativetest: native
	dist/mochiberry-native

cross:
	sh scripts/cross-build.sh

# Transpilers: JS -> freestanding C, JS -> inline assembly (gas/llvm),
# JS -> Berry assembler (.basm for beasm).
transpile: libmochiberry
	sh scripts/transpile-c.sh examples/app_mochiberry.js dist/transpile/app.c --build
	dist/transpile/app-native
	sh scripts/transpile-asm.sh examples/app_mochiberry.js dist/transpile/app_asm.S --build
	dist/transpile/app_asm-native

basm: libmochiberry
	sh scripts/transpile-basm.sh examples/app_mochiberry.js dist/transpile/app.basm

# Sunat GC build: the garbage collector is circumcised out of the runtime;
# every allocation lives in one deterministic mbjs-mem arena (bump, no
# per-object free) that is reclaimed in bulk at teardown. Artifacts in
# dist/sunat/. The sunat library must never be linked together with the
# normal libmochiberry (same MBJS_* symbols, different memory semantics).
sunat: libmochiberry
	sh scripts/build-sunat.sh

sunattest: sunat
	@mkdir -p $(BUILD_DIR)
	$(CC) -O2 -DMBJS_SUNAT_GC -I. -Idist/sunat tests/test_sunat.c \
		-Ldist/sunat -lmochiberry -Wl,-rpath,'$(CURDIR)/dist/sunat' \
		-o $(BUILD_DIR)/test-sunat -lm
	$(BUILD_DIR)/test-sunat
	dist/sunat/mbjs-sunat -e 'var a={}; a.self=a; var s=""; for (var i=0;i<5000;i++) s+=i; "ok len="+s.length+" cycle-ok="+a.self.self.self.self.n===undefined ? "cycle" : "alive"'
	dist/sunat/mbjs-sunat --embed-arena -e '2+3*4'

# Build the Berry assembler (beasm/beasm.c) as a host tool.
beasm:
	@mkdir -p build
	$(CC) -O2 -o build/beasm beasm/beasm.c
	@echo "beasm: build/beasm ready"

# MBJS -> BeASM -> Berry OS native binary (app bytecode + runtime bridge,
# assembled by beasm, verified on the host against libmochiberry).
berry: libmochiberry beasm
	sh scripts/build-berry.sh examples/app_mochiberry.js dist/berry/app_mochiberry
	sh scripts/build-berry.sh examples/aot_demo.js dist/berry/aot_demo
	sh scripts/build-berry.sh examples/bench_fib.js dist/berry/bench_fib

# 16-bit (x86_16) freestanding check: mbjs-mem.c must compile in real-mode
# 16-bit mode (gcc -m16, 386+ real mode) with no libc references, like the
# baremetal-check above but for the 16-bit target. Gracefully SKIPs when the
# host compiler has no -m16 (needs 32-bit multilib: apt-get install gcc-multilib).
x86_16-check:
	@mkdir -p $(BUILD_DIR)
	@if printf '#include <string.h>\nint f(void){return 0;}\n' | $(CC) -m16 -march=i386 -x c -c - -o $(BUILD_DIR)/m16probe.o 2>/dev/null; then \
		echo "16-bit toolchain OK (-m16)"; \
		$(CC) -m16 -march=i386 -DMBJS_MEM_NO_LIBC -ffreestanding -nostdlib -I. -c mbjs-mem.c -o $(BUILD_DIR)/mbjs-mem-x16.o && \
		if nm $(BUILD_DIR)/mbjs-mem-x16.o | grep -E ' U (malloc|free|realloc|calloc|memcpy|memset|memmove|str)'; then echo "FAIL: libc refs in 16-bit mbjs-mem.o"; exit 1; fi; \
		echo "PASS: mbjs-mem.o (-m16, MBJS_MEM_NO_LIBC) has zero libc references"; \
		$(CC) -m16 -march=i386 -DMBJS_MEM_NO_LIBC -ffreestanding -nostdlib -I. -Iplatform/baremetal -c platform/baremetal/mbjs_baremetal.c -o $(BUILD_DIR)/mbjs-baremetal-x16.o && \
		echo "PASS: baremetal adapter compiles freestanding in -m16 real mode"; \
		echo "== x86_16-check OK =="; \
	else \
		echo "SKIP: host cc has no usable -m16 (install gcc-multilib or ia16-elf-gcc)"; \
	fi

# Verify the memory foundation and bare-metal adapter compile with no libc
# (region-backed arena, freestanding flags) and emit no libc symbols.
baremetal-check:
	@mkdir -p $(BUILD_DIR)
	$(CC) -DMBJS_MEM_NO_LIBC -ffreestanding -nostdlib -I. -c mbjs-mem.c -o $(BUILD_DIR)/mbjs-mem-bare.o
	@if nm $(BUILD_DIR)/mbjs-mem-bare.o | grep -E ' U (malloc|free|realloc|calloc|memcpy|memset|memmove|str)'; then \
		echo "FAIL: libc references found in mbjs-mem.o"; exit 1; \
	fi
	@echo "PASS: mbjs-mem.o (MBJS_MEM_NO_LIBC) has zero libc references"
	$(CC) -DMBJS_MEM_NO_LIBC -ffreestanding -nostdlib -I. -Iplatform/baremetal -c platform/baremetal/mbjs_baremetal.c -o $(BUILD_DIR)/mbjs-baremetal.o
	$(CC) -Wall -Wextra -I. -Iplatform/baremetal -fsyntax-only platform/baremetal/mbjs_baremetal.c
	@echo "PASS: baremetal adapter compiles freestanding + with -Wall -Wextra"
	@echo "== baremetal-check OK =="

ota: libmochiberry
	sh scripts/make-ota.sh

microbench: $(MBJS)
	$(MBJS) tests/microbench.js

# Three-way engine benchmark: interpreter vs JIT vs AOT native.
bench: libmochiberry
	sh scripts/bench.sh

unicode_gen: $(BUILD_DIR)
	cmake --build $(BUILD_DIR) --target unicode_gen

libunicode-table.h: unicode_gen
	$(BUILD_DIR)/unicode_gen unicode $@

.PHONY: all amalgam ctest cxxtest debug fuzz jscheck install clean codegen distclean stats test test262 test262-update test262-check purify purify-fix purity-test patchtest hosttest v8test memtest jittest libmochiberry ota native nativetest cross baremetal-check x86_16-check baremetal transpile basm beasm berry bench microbench unicode_gen takegawa takegawatest $(MBJS) $(MBJSC)
