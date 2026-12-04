# CMake toolchain of the Ladybird port: Linux as far as CMake and the ports are
# concerned, with the compiler wrappers that build for mlibc (instantos-cc).
set(INSTANTOS ON)
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_VERSION 6.0)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

get_filename_component(INSTANTOS_PORT "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
get_filename_component(INSTANTOS_TREE "${INSTANTOS_PORT}/../.." ABSOLUTE)
if (DEFINED ENV{MLIBC_ROOT})
    set(INSTANTOS_SYSROOT "$ENV{MLIBC_ROOT}")
else()
    set(INSTANTOS_SYSROOT "${INSTANTOS_TREE}/build/mlibc-root")
endif()

set(CMAKE_C_COMPILER "${INSTANTOS_PORT}/instantos-cc")
set(CMAKE_CXX_COMPILER "${INSTANTOS_PORT}/instantos-c++")
set(CMAKE_ASM_COMPILER "${INSTANTOS_PORT}/instantos-cc")
set(CMAKE_C_COMPILER_TARGET x86_64-unknown-linux-musl)
set(CMAKE_CXX_COMPILER_TARGET x86_64-unknown-linux-musl)
set(CMAKE_AR /usr/lib/llvm-20/bin/llvm-ar CACHE FILEPATH "")
set(CMAKE_RANLIB /usr/lib/llvm-20/bin/llvm-ranlib CACHE FILEPATH "")
set(CMAKE_NM /usr/lib/llvm-20/bin/llvm-nm CACHE FILEPATH "")
set(CMAKE_OBJCOPY /usr/lib/llvm-20/bin/llvm-objcopy CACHE FILEPATH "")
set(CMAKE_STRIP /usr/lib/llvm-20/bin/llvm-strip CACHE FILEPATH "")
set(CMAKE_OBJDUMP /usr/lib/llvm-20/bin/llvm-objdump CACHE FILEPATH "")
set(CMAKE_READELF /usr/lib/llvm-20/bin/llvm-readelf CACHE FILEPATH "")
set(CMAKE_LINKER /usr/lib/llvm-20/bin/ld.lld CACHE FILEPATH "")

# mlibc's dlopen lives in libc; -lpthread, -lm and the others are there too.
set(CMAKE_THREAD_LIBS_INIT "")
set(CMAKE_HAVE_THREADS_LIBRARY 1)
set(CMAKE_USE_PTHREADS_INIT 1)
set(THREADS_PREFER_PTHREAD_FLAG OFF)

# Programs from the host; headers, libraries and packages only from the sysroot
# and what vcpkg installed (it adds its own prefix to the search root).
list(APPEND CMAKE_FIND_ROOT_PATH "${INSTANTOS_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# A vcpkg triplet's flags (VCPKG_C_FLAGS and friends), as its own toolchains do.
if (NOT _INSTANTOS_TOOLCHAIN_FLAGS)
    set(_INSTANTOS_TOOLCHAIN_FLAGS 1)
    foreach (lang C CXX)
        string(APPEND CMAKE_${lang}_FLAGS_INIT " ${VCPKG_${lang}_FLAGS}")
        string(APPEND CMAKE_${lang}_FLAGS_RELEASE_INIT " ${VCPKG_${lang}_FLAGS_RELEASE}")
        string(APPEND CMAKE_${lang}_FLAGS_DEBUG_INIT " ${VCPKG_${lang}_FLAGS_DEBUG}")
    endforeach()
    foreach (kind EXE SHARED MODULE)
        string(APPEND CMAKE_${kind}_LINKER_FLAGS_INIT " ${VCPKG_LINKER_FLAGS}")
        string(APPEND CMAKE_${kind}_LINKER_FLAGS_RELEASE_INIT " ${VCPKG_LINKER_FLAGS_RELEASE}")
    endforeach()
endif()
