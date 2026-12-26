# berry4: macOS arm64 cross from Linux via zig cc (no Xcode SDK needed for
# libc/libSystem; zig ships Darwin headers + .tbd stubs). Runtime UNTESTED.
# Usage: cmake -DCMAKE_TOOLCHAIN_FILE=toolchain/macos-arm64-zig.cmake \
#              -DZIG=/path/to/zig -DOPENSSL_ROOT_DIR=out/openssl-macos-arm64 ..
# Host exe must link -Wl,-export_dynamic so native modules resolve MBJS_*
# via dlopen(NULL)/dlsym (berry2 already adds this for Apple).
set(CMAKE_SYSTEM_NAME Darwin)
set(CMAKE_SYSTEM_PROCESSOR arm64)
get_filename_component(_tc_dir "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
set(CMAKE_C_COMPILER   "${_tc_dir}/zig-cc-macos-arm64.sh")
set(CMAKE_CXX_COMPILER "${_tc_dir}/zig-cxx-macos-arm64.sh")
set(CMAKE_AR      "${_tc_dir}/zig-ar.sh")
set(CMAKE_RANLIB  "${_tc_dir}/zig-ranlib.sh")
set(CMAKE_OSX_ARCHITECTURES arm64)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
# Native modules: .dylib, install_name @rpath/<name>.dylib (see build-apple.sh)
set(CMAKE_SHARED_LIBRARY_SUFFIX ".dylib")
set(CMAKE_INSTALL_RPATH "@loader_path")
