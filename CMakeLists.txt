cmake_minimum_required(VERSION 3.20)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
project(InstantOS C CXX ASM)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_ASM_NASM_OBJECT_FORMAT win64)

set(CMAKE_ASM_NASM_FLAGS "" CACHE STRING "" FORCE)
set(CMAKE_ASM_NASM_FLAGS_DEBUG "" CACHE STRING "" FORCE)
set(CMAKE_ASM_NASM_FLAGS_RELEASE "" CACHE STRING "" FORCE)

enable_language(ASM_NASM)

foreach(lang C CXX)
    foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set(CMAKE_${lang}_FLAGS_${cfg} "" CACHE STRING "" FORCE)
    endforeach()
endforeach()
set(CMAKE_C_FLAGS   "" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS "" CACHE STRING "" FORCE)

foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_EXE_LINKER_FLAGS_${cfg} "" CACHE STRING "" FORCE)
endforeach()
set(CMAKE_EXE_LINKER_FLAGS "" CACHE STRING "" FORCE)

set(BASE_CXX_FLAGS
    -fno-rtti
    -fno-exceptions
    -fshort-wchar
    -ffreestanding
    -fno-threadsafe-statics
    -fno-inline
    -fno-use-cxa-atexit
    -fno-omit-frame-pointer
    -nodefaultlibs
    -nostdinc++
    -Xclang --dependent-lib=
)

set(UEFI_CXX_FLAGS
    -fno-rtti
    -fno-exceptions
    -target x86_64-unknown-windows
)

set(SIZE_CXX_FLAGS
    -Oz
    -ffunction-sections
    -fdata-sections
    -fomit-frame-pointer
)

set(SIZE_LINK_OPTIONS
    -Wl,/OPT:REF
    -Wl,/OPT:ICF
)

set(EFI_LINK_OPTIONS
    -target x86_64-unknown-windows
    -nostdlib
    -nostartfiles
    -nodefaultlibs
    -fuse-ld=lld-link
    -Wl,/nodefaultlib
)

add_subdirectory(outside/iUserApps)

include(ExternalProject)
include(cmake/InstantOSMlibc.cmake)
include(cmake/InstantOSTcc.cmake)

set(MKINITRD_INSTALL_DIR ${CMAKE_BINARY_DIR}/mkInitrd_host)

ExternalProject_Add(mkInitrd_proj
    SOURCE_DIR  ${CMAKE_SOURCE_DIR}/tools/mkInitrd
    BINARY_DIR  ${CMAKE_BINARY_DIR}/mkInitrd_build
    INSTALL_DIR ${MKINITRD_INSTALL_DIR}
    CMAKE_ARGS
        -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
        -DCMAKE_BUILD_TYPE=MinSizeRel
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR>
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS ${CMAKE_BINARY_DIR}/mkInitrd_build/mkInitrd
)

set(MKINITRD_EXE ${CMAKE_BINARY_DIR}/mkInitrd_build/mkInitrd)

ExternalProject_Add(mkidrv_proj
    SOURCE_DIR  ${CMAKE_SOURCE_DIR}/tools/mkidrv
    BINARY_DIR  ${CMAKE_BINARY_DIR}/mkidrv_build
    CMAKE_ARGS  -DCMAKE_BUILD_TYPE=MinSizeRel
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR>
    INSTALL_COMMAND ""
    BUILD_ALWAYS ON
    BUILD_BYPRODUCTS ${CMAKE_BINARY_DIR}/mkidrv_build/mkidrv
)
set(MKIDRV_EXE ${CMAKE_BINARY_DIR}/mkidrv_build/mkidrv)
set(IDRV_INITRD_ENTRIES)
set(IDRV_INITRD_DEPENDS)
add_custom_target(idrv_modules)   # every module (test images build this)

function(add_idrv_module name)
    set(sources ${ARGN})
    set(test_only OFF)
    list(GET sources 0 first)
    if(first STREQUAL "TEST")
        set(test_only ON)
        list(REMOVE_AT sources 0)
    endif()
    set(dll ${name}_idrv_dll)
    add_executable(${dll} ${sources} ${CMAKE_SOURCE_DIR}/modules/sdk/idrv_runtime.cpp)
    target_include_directories(${dll} PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/modules/sdk)
    target_compile_options(${dll} PRIVATE
        ${BASE_CXX_FLAGS} ${UEFI_CXX_FLAGS} ${SIZE_CXX_FLAGS}
        -mno-stack-arg-probe -DIDRV_BUILDING_MODULE=1)
    target_link_options(${dll} PRIVATE
        ${EFI_LINK_OPTIONS} ${SIZE_LINK_OPTIONS}
        -Wl,/dll -Wl,/noentry -Wl,/base:0x180000000)
    set_target_properties(${dll} PROPERTIES OUTPUT_NAME ${name} SUFFIX ".dll")
    if(test_only)
        set(out_dir ${CMAKE_BINARY_DIR}/drivers-test)
    else()
        set(out_dir ${CMAKE_BINARY_DIR}/drivers)
    endif()
    set(out ${out_dir}/${name}.idrv)
    add_custom_command(
        OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${out_dir}
        COMMAND ${MKIDRV_EXE} $<TARGET_FILE:${dll}> ${out}
        DEPENDS ${dll} mkidrv_proj
        VERBATIM
    )
    add_custom_target(${name}_idrv ALL DEPENDS ${out})
    add_dependencies(idrv_modules ${name}_idrv)
    if(NOT test_only)
        set(IDRV_INITRD_ENTRIES ${IDRV_INITRD_ENTRIES} System/Drivers/${name}.idrv:${out} PARENT_SCOPE)
        set(IDRV_INITRD_DEPENDS ${IDRV_INITRD_DEPENDS} ${out} PARENT_SCOPE)
    endif()
endfunction()

add_idrv_module(pcnet modules/pcnet/pcnet.cpp)
add_idrv_module(rtl8139 modules/rtl8139/rtl8139.cpp)
add_idrv_module(vmxnet3 modules/vmxnet3/vmxnet3.cpp)
add_idrv_module(virtio-net modules/virtio-net/virtio_net.cpp)
add_idrv_module(e1000 modules/e1000/e1000.cpp)
add_idrv_module(rtl8169 modules/rtl8169/rtl8169.cpp)
add_idrv_module(hda modules/hda/hda.cpp)
add_idrv_module(idrvtest TEST modules/idrvtest/idrvtest.cpp)
include(modules/linuxkpi/linuxkpi.cmake OPTIONAL)   # Linux drivers (plans/linux-drivers.md)

set(INITRD_IMG ${CMAKE_BINARY_DIR}/initrd.img)

set(TCC_INITRD_ENTRIES)
set(TCC_INITRD_DEPENDS)
if(INSTANTOS_ENABLE_TCC)
    list(APPEND TCC_INITRD_ENTRIES
        bin/tcc:${CMAKE_BINARY_DIR}/tcc
        bin/tcc-hello.c:${CMAKE_SOURCE_DIR}/tools/tcc/hello.c
        lib/crt0.o:${INSTANTOS_TCC_SYSROOT_DIR}/lib/crt0.o
        lib/crt1.o:${INSTANTOS_TCC_SYSROOT_DIR}/lib/crt1.o
        lib/Scrt1.o:${INSTANTOS_TCC_SYSROOT_DIR}/lib/Scrt1.o
        lib/crti.o:${INSTANTOS_TCC_SYSROOT_DIR}/lib/crti.o
        lib/crtn.o:${INSTANTOS_TCC_SYSROOT_DIR}/lib/crtn.o
        lib/libc.so:${INSTANTOS_TCC_SYSROOT_DIR}/lib/libc.so
        lib/tcc/libtcc1.a:${INSTANTOS_TCC_SYSROOT_DIR}/lib/tcc/libtcc1.a
    )
    list(APPEND TCC_INITRD_DEPENDS
        tcc
        ${CMAKE_SOURCE_DIR}/tools/tcc/hello.c
        ${INSTANTOS_TCC_SYSROOT_DIR}/lib/crt0.o
        ${INSTANTOS_TCC_SYSROOT_DIR}/lib/crt1.o
        ${INSTANTOS_TCC_SYSROOT_DIR}/lib/Scrt1.o
        ${INSTANTOS_TCC_SYSROOT_DIR}/lib/crti.o
        ${INSTANTOS_TCC_SYSROOT_DIR}/lib/crtn.o
        ${INSTANTOS_TCC_SYSROOT_DIR}/lib/libc.so
        ${INSTANTOS_TCC_SYSROOT_DIR}/lib/tcc/libtcc1.a
    )

    file(GLOB_RECURSE TCC_INITRD_HEADERS CONFIGURE_DEPENDS
        ${CMAKE_SOURCE_DIR}/outside/iUserApps/outside/ilibcxx/include/*.h
    )
    foreach(header_file IN LISTS TCC_INITRD_HEADERS)
        if(NOT IS_DIRECTORY ${header_file})
            file(RELATIVE_PATH header_rel
                ${CMAKE_SOURCE_DIR}/outside/iUserApps/outside/ilibcxx/include
                ${header_file}
            )
            # libc headers live in the system include path (/include). tcc's own
            # compiler headers (stdarg.h/stddef.h/etc.) must NOT be overwritten by
            # these, so they are staged separately into /lib/tcc/include below.
            set(header_initrd_name "include/${header_rel}")
            string(LENGTH "${header_initrd_name}" header_initrd_name_length)
            if(header_initrd_name_length GREATER_EQUAL 64)
                message(FATAL_ERROR "TCC initrd header path is too long: ${header_initrd_name}")
            endif()
            list(APPEND TCC_INITRD_ENTRIES
                ${header_initrd_name}:${header_file}
            )
            list(APPEND TCC_INITRD_DEPENDS ${header_file})
        endif()
    endforeach()

    # tcc's own compiler-builtin headers (stdarg.h, stddef.h, varargs.h, ...).
    # These define tcc-compatible va_list/etc. and must take precedence in
    # tcc's private include dir (/lib/tcc/include, first on the search path).
    file(GLOB TCC_NATIVE_HEADERS CONFIGURE_DEPENDS
        ${CMAKE_SOURCE_DIR}/outside/iUserApps/outside/tinycc/include/*.h
    )
    foreach(header_file IN LISTS TCC_NATIVE_HEADERS)
        if(NOT IS_DIRECTORY ${header_file})
            get_filename_component(header_name ${header_file} NAME)
            list(APPEND TCC_INITRD_ENTRIES
                lib/tcc/include/${header_name}:${header_file}
            )
            list(APPEND TCC_INITRD_DEPENDS ${header_file})
        endif()
    endforeach()
endif()

# Optional GNU bash + mlibc runtime. These are produced by tools/build-mlibc.sh
# and tools/build-bash.sh (not by this CMake build), so they are bundled into
# the initrd only when present.
set(BASH_INITRD_ENTRIES "")
set(BASH_INITRD_DEPENDS "")
set(INSTANTOS_BASH_BINARY "${CMAKE_BINARY_DIR}/bash")
set(INSTANTOS_MLIBC_LIB_DIR "${CMAKE_BINARY_DIR}/mlibc-root/lib")
if(EXISTS "${INSTANTOS_BASH_BINARY}" AND EXISTS "${INSTANTOS_MLIBC_LIB_DIR}/libc.so")
    # bash is also /bin/sh (the initrd has no links): make, shell scripts and
    # configure scripts run /bin/sh (tools/make-dev-disk.sh's toolchain).
    list(APPEND BASH_INITRD_ENTRIES
        bin/bash:${INSTANTOS_BASH_BINARY}
        bin/sh:${INSTANTOS_BASH_BINARY}
        lib/mlibc/ld-instantos.so:${INSTANTOS_MLIBC_LIB_DIR}/ld-instantos.so
        lib/mlibc/libc.so:${INSTANTOS_MLIBC_LIB_DIR}/libc.so
        lib/mlibc/libdl.so:${INSTANTOS_MLIBC_LIB_DIR}/libdl.so
    )
    list(APPEND BASH_INITRD_DEPENDS
        ${INSTANTOS_BASH_BINARY}
        ${INSTANTOS_MLIBC_LIB_DIR}/libc.so
        ${INSTANTOS_MLIBC_LIB_DIR}/libdl.so
        ${INSTANTOS_MLIBC_LIB_DIR}/ld-instantos.so
    )
    message(STATUS "Bundling GNU bash + mlibc runtime into initrd")
else()
    message(STATUS "bash/mlibc artifacts not found; skipping (run tools/build-mlibc.sh + tools/build-bash.sh)")
endif()

# The graphics compositor on mlibc and libc++ (step 8a,
# tools/build-compositor-mlibc.sh, so it can link Mesa) whenever the mlibc
# runtime and libc++ are built; the native one (ilibcxx) otherwise, or with
# -DINSTANTOS_COMPOSITOR_MLIBC=OFF. Either is /bin/graphics-compositor.
option(INSTANTOS_COMPOSITOR_MLIBC "Build the graphics compositor on mlibc when mlibc and libc++ are built" ON)
set(INSTANTOS_COMPOSITOR_BINARY ${CMAKE_BINARY_DIR}/graphics-compositor)
set(COMPOSITOR_MLIBC_DEPENDS "")
if(INSTANTOS_COMPOSITOR_MLIBC AND EXISTS "${INSTANTOS_MLIBC_LIB_DIR}/libc.so" AND EXISTS "${INSTANTOS_MLIBC_LIB_DIR}/libc++.a")
    set(_ilibcxx ${CMAKE_SOURCE_DIR}/outside/iUserApps/outside/ilibcxx)
    set(_compositor ${CMAKE_SOURCE_DIR}/outside/iUserApps/graphics-compositor)
    file(GLOB COMPOSITOR_MLIBC_SOURCES CONFIGURE_DEPENDS
        ${_compositor}/src/*.cpp ${_compositor}/src/*.hpp ${_compositor}/mlibc/shim/*.hpp
        ${_ilibcxx}/src/ui/*.cpp ${_ilibcxx}/include/ui/*.hpp ${_ilibcxx}/src/svg_renderer.cpp ${_ilibcxx}/src/syscall.cpp
        ${_ilibcxx}/include/syscall.hpp ${_ilibcxx}/include/resizer.hpp ${_ilibcxx}/include/anti_aliasing.hpp
        ${_ilibcxx}/include/service_protocol.hpp ${_ilibcxx}/include/svg_renderer.hpp ${_ilibcxx}/include/time.hpp
        ${_ilibcxx}/include/instantos/audio.h ${_ilibcxx}/include/instantos/paths.h ${_ilibcxx}/include/instantos/clipboard.h ${_ilibcxx}/include/instantos/settings.h ${_ilibcxx}/include/instantos/accounts.h ${_ilibcxx}/include/stb_image_write.h)
    set(INSTANTOS_COMPOSITOR_BINARY ${CMAKE_BINARY_DIR}/compositor-mlibc/graphics-compositor)
    add_custom_command(
        OUTPUT ${INSTANTOS_COMPOSITOR_BINARY}
        COMMAND ${CMAKE_COMMAND} -E env MLIBC_ROOT=${CMAKE_BINARY_DIR}/mlibc-root
                COMPOSITOR_MLIBC_OUT=${CMAKE_BINARY_DIR}/compositor-mlibc
                bash ${CMAKE_SOURCE_DIR}/tools/build-compositor-mlibc.sh
        DEPENDS ${COMPOSITOR_MLIBC_SOURCES} ${CMAKE_SOURCE_DIR}/tools/build-compositor-mlibc.sh
                ${INSTANTOS_MLIBC_LIB_DIR}/libc.so ${INSTANTOS_MLIBC_LIB_DIR}/libc++.a
        COMMENT "Building the graphics compositor on mlibc"
        VERBATIM)
    list(APPEND COMPOSITOR_MLIBC_DEPENDS ${INSTANTOS_COMPOSITOR_BINARY})
endif()

# Network and system tools (ping, nslookup/host, netcfg, sntp, dmesg, lsmod, modload, mounts/mount) are mlibc programs, built here
# whenever the mlibc runtime is; curl comes from tools/build-curl.sh and is
# bundled when present.
set(NET_TOOLS_INITRD_ENTRIES "")
set(NET_TOOLS_DEPENDS "")
set(NET_TOOLS_DIR "${CMAKE_BINARY_DIR}/net-tools")
set(NET_TOOLS_SOURCE_DIR "${CMAKE_SOURCE_DIR}/outside/iUserApps/net-tools/src")
if(EXISTS "${INSTANTOS_MLIBC_LIB_DIR}/libc.so" AND EXISTS "${INSTANTOS_MLIBC_LIB_DIR}/crt1.o")
    set(NET_TOOLS_CFLAGS --target=x86_64-unknown-elf -ffreestanding -fPIE -fno-stack-protector -O2
        -nostdlibinc -isystem ${CMAKE_BINARY_DIR}/mlibc-root/include -D_GNU_SOURCE -Wall)
    set(NET_TOOLS_LDFLAGS --target=x86_64-unknown-elf -pie -nostdlib -fuse-ld=lld
        -L${INSTANTOS_MLIBC_LIB_DIR} -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc
        ${INSTANTOS_MLIBC_LIB_DIR}/crt1.o)
    foreach(tool ping nslookup netcfg sntp dmesg unix-test lsmod modload instant-install kprof audio-test mounts su schedlat capture-test)
        add_custom_command(
            OUTPUT ${NET_TOOLS_DIR}/${tool}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${NET_TOOLS_DIR}
            COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_CFLAGS} -c ${NET_TOOLS_SOURCE_DIR}/${tool}.c -o ${NET_TOOLS_DIR}/${tool}.o
            COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_LDFLAGS} -o ${NET_TOOLS_DIR}/${tool} ${NET_TOOLS_DIR}/${tool}.o -lc
            DEPENDS ${NET_TOOLS_SOURCE_DIR}/${tool}.c ${NET_TOOLS_SOURCE_DIR}/instantos_net.h ${INSTANTOS_MLIBC_LIB_DIR}/libc.so
            COMMENT "Building ${tool} against mlibc"
            VERBATIM
        )
        list(APPEND NET_TOOLS_INITRD_ENTRIES bin/${tool}:${NET_TOOLS_DIR}/${tool})
        list(APPEND NET_TOOLS_DEPENDS ${NET_TOOLS_DIR}/${tool})
    endforeach()
    list(APPEND NET_TOOLS_INITRD_ENTRIES bin/host:${NET_TOOLS_DIR}/nslookup)
    # The Store's command (plans/store.md): needs OpenSSL's libcrypto for the
    # catalog's signature and the downloads' checksums, and at run time curl
    # and tar. The store's CA and catalog key (assets/store, public halves of
    # tools/store/make-keys.sh) go to /etc/ssl with the other certificates.
    if(EXISTS "${CMAKE_BINARY_DIR}/mlibc-root/lib/libcrypto.so" AND EXISTS "${CMAKE_SOURCE_DIR}/assets/store/store-key.pem")
        add_custom_command(
            OUTPUT ${NET_TOOLS_DIR}/store
            COMMAND ${CMAKE_COMMAND} -E make_directory ${NET_TOOLS_DIR}
            COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_CFLAGS} -c ${NET_TOOLS_SOURCE_DIR}/store.c -o ${NET_TOOLS_DIR}/store.o
            COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_LDFLAGS} -L${CMAKE_BINARY_DIR}/mlibc-root/lib -o ${NET_TOOLS_DIR}/store ${NET_TOOLS_DIR}/store.o -lcrypto -lc
            DEPENDS ${NET_TOOLS_SOURCE_DIR}/store.c ${INSTANTOS_MLIBC_LIB_DIR}/libc.so
            COMMENT "Building store against mlibc"
            VERBATIM
        )
        list(APPEND NET_TOOLS_INITRD_ENTRIES bin/store:${NET_TOOLS_DIR}/store
            ssl/store-ca.pem:${CMAKE_SOURCE_DIR}/assets/store/store-ca.pem
            ssl/store-key.pem:${CMAKE_SOURCE_DIR}/assets/store/store-key.pem
            ssl/release-key.pem:${CMAKE_SOURCE_DIR}/assets/update/release-key.pem)
        list(APPEND NET_TOOLS_DEPENDS ${NET_TOOLS_DIR}/store)
    endif()
    # System updates (plans/update-service.md): /bin/zupdate, also run as the
    # boot service /bin/update-manager. libcurl (static, OpenSSL), zlib for the
    # objects, zstd's decoder for the patches (tools/build-zstd.sh).
    set(ZUPDATE_LIBS ${CMAKE_BINARY_DIR}/mlibc-root/lib/libcurl.a ${CMAKE_BINARY_DIR}/mlibc-root/lib/libz.a
        ${CMAKE_BINARY_DIR}/mlibc-root/lib/libzstd.a ${CMAKE_BINARY_DIR}/mlibc-root/lib/libcrypto.so)
    set(ZUPDATE_OK ON)
    foreach(lib IN LISTS ZUPDATE_LIBS)
        if(NOT EXISTS "${lib}")
            set(ZUPDATE_OK OFF)
        endif()
    endforeach()
    if(ZUPDATE_OK AND EXISTS "${CMAKE_SOURCE_DIR}/assets/update/release-key.pem")
        add_custom_command(
            OUTPUT ${NET_TOOLS_DIR}/zupdate
            COMMAND ${CMAKE_COMMAND} -E make_directory ${NET_TOOLS_DIR}
            COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_CFLAGS} -c ${NET_TOOLS_SOURCE_DIR}/zupdate.c -o ${NET_TOOLS_DIR}/zupdate.o
            COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_LDFLAGS} -L${CMAKE_BINARY_DIR}/mlibc-root/lib -o ${NET_TOOLS_DIR}/zupdate
                ${NET_TOOLS_DIR}/zupdate.o ${CMAKE_BINARY_DIR}/mlibc-root/lib/libcurl.a ${CMAKE_BINARY_DIR}/mlibc-root/lib/libzstd.a
                ${CMAKE_BINARY_DIR}/mlibc-root/lib/libz.a -lssl -lcrypto -lc
            DEPENDS ${NET_TOOLS_SOURCE_DIR}/zupdate.c ${INSTANTOS_MLIBC_LIB_DIR}/libc.so ${ZUPDATE_LIBS}
                ${CMAKE_SOURCE_DIR}/outside/iUserApps/outside/ilibcxx/include/instantos/settings.h
            COMMENT "Building zupdate against mlibc"
            VERBATIM
        )
        list(APPEND NET_TOOLS_INITRD_ENTRIES bin/zupdate:${NET_TOOLS_DIR}/zupdate bin/update-manager:${NET_TOOLS_DIR}/zupdate)
        list(APPEND NET_TOOLS_DEPENDS ${NET_TOOLS_DIR}/zupdate)
    endif()
    # A bundle's NAME.app that runs stuff/bin/NAME (Ladybird's). The image keeps
    # Ladybird's bundle files in /lib/install/Ladybird: instant-install --update
    # completes an installed /opt/ladybird moved to /Apps/Ladybird/stuff with
    # them when the image has no Ladybird tarball (plans/layout.md).
    set(BUNDLE_LAUNCHER_SRC ${CMAKE_SOURCE_DIR}/outside/iUserApps/bundle-launcher/launcher.c)
    add_custom_command(
        OUTPUT ${NET_TOOLS_DIR}/bundle-launcher
        COMMAND ${CMAKE_COMMAND} -E make_directory ${NET_TOOLS_DIR}
        COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_CFLAGS} -c ${BUNDLE_LAUNCHER_SRC} -o ${NET_TOOLS_DIR}/bundle-launcher.o
        COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_LDFLAGS} -o ${NET_TOOLS_DIR}/bundle-launcher ${NET_TOOLS_DIR}/bundle-launcher.o -lc
        DEPENDS ${BUNDLE_LAUNCHER_SRC} ${INSTANTOS_MLIBC_LIB_DIR}/libc.so
        COMMENT "Building the bundle launcher against mlibc"
        VERBATIM
    )
    list(APPEND NET_TOOLS_INITRD_ENTRIES
        lib/install/Ladybird/ladybird.app:${NET_TOOLS_DIR}/bundle-launcher
        lib/install/Ladybird/app.json:${CMAKE_SOURCE_DIR}/tools/ladybird-port/app.json
        lib/install/Ladybird/ladybird.svg:${CMAKE_SOURCE_DIR}/assets/icons/globe.svg)
    list(APPEND NET_TOOLS_DEPENDS ${NET_TOOLS_DIR}/bundle-launcher ${CMAKE_SOURCE_DIR}/tools/ladybird-port/app.json)
    # mounts lists the mounts (/etc/mtab + statvfs); nothing else provides mount.
    list(APPEND NET_TOOLS_INITRD_ENTRIES bin/mount:${NET_TOOLS_DIR}/mounts)
    # mke2fs and e2fsck (tools/build-e2fsprogs.sh), for instant-install.
    if(EXISTS "${CMAKE_BINARY_DIR}/e2fsprogs/mke2fs")
        list(APPEND NET_TOOLS_INITRD_ENTRIES
            bin/mke2fs:${CMAKE_BINARY_DIR}/e2fsprogs/mke2fs
            bin/e2fsck:${CMAKE_BINARY_DIR}/e2fsprogs/e2fsck
            lib/e2fsprogs/mke2fs.conf:${CMAKE_SOURCE_DIR}/tools/e2fsprogs/mke2fs.conf)
        list(APPEND NET_TOOLS_DEPENDS ${CMAKE_BINARY_DIR}/e2fsprogs/mke2fs ${CMAKE_BINARY_DIR}/e2fsprogs/e2fsck)
    endif()
    # The GNU userland (tools/build-coreutils.sh, tools/build-gnu-tool.sh): cat,
    # ls, cp, ..., tar and gzip (a toolchain tarball unpacks with them), make
    # and the text tools, about 13 MB. Each is bundled when it was built.
    file(GLOB GNU_COREUTILS CONFIGURE_DEPENDS ${CMAKE_BINARY_DIR}/coreutils/*)
    foreach(gnu_tool ${GNU_COREUTILS})
        get_filename_component(gnu_name ${gnu_tool} NAME)
        list(APPEND NET_TOOLS_INITRD_ENTRIES bin/${gnu_name}:${gnu_tool})
        list(APPEND NET_TOOLS_DEPENDS ${gnu_tool})
    endforeach()
    foreach(gnu_name tar gzip make sed grep awk diff cmp m4)
        if(EXISTS "${CMAKE_BINARY_DIR}/${gnu_name}")
            list(APPEND NET_TOOLS_INITRD_ENTRIES bin/${gnu_name}:${CMAKE_BINARY_DIR}/${gnu_name})
            list(APPEND NET_TOOLS_DEPENDS ${CMAKE_BINARY_DIR}/${gnu_name})
        endif()
    endforeach()
    if(EXISTS "${CMAKE_BINARY_DIR}/awk")
        list(APPEND NET_TOOLS_INITRD_ENTRIES bin/gawk:${CMAKE_BINARY_DIR}/awk)
    endif()
    if(EXISTS "${CMAKE_BINARY_DIR}/gzip")
        list(APPEND NET_TOOLS_INITRD_ENTRIES bin/gunzip:${CMAKE_SOURCE_DIR}/tools/gnu-scripts/gunzip)
    endif()
    if(EXISTS "${CMAKE_BINARY_DIR}/grep")
        list(APPEND NET_TOOLS_INITRD_ENTRIES
            bin/egrep:${CMAKE_SOURCE_DIR}/tools/gcc-selfhost/egrep
            bin/fgrep:${CMAKE_SOURCE_DIR}/tools/gcc-selfhost/fgrep)
    endif()
    # OpenSSL (tools/build-openssl.sh): its libraries where mlibc's loader
    # looks, the openssl command, and its configuration in /etc/ssl (OPENSSLDIR;
    # cert.pem, its default CA file, goes with the CA bundle below).
    if(EXISTS "${CMAKE_BINARY_DIR}/openssl/libcrypto.so.3")
        foreach(ssl_lib libcrypto.so.3 libssl.so.3)
            list(APPEND NET_TOOLS_INITRD_ENTRIES lib/mlibc/${ssl_lib}:${CMAKE_BINARY_DIR}/openssl/${ssl_lib})
            list(APPEND NET_TOOLS_DEPENDS ${CMAKE_BINARY_DIR}/openssl/${ssl_lib})
        endforeach()
        list(APPEND NET_TOOLS_INITRD_ENTRIES
            bin/openssl:${CMAKE_BINARY_DIR}/openssl/openssl
            ssl/openssl.cnf:${CMAKE_SOURCE_DIR}/tools/openssl-smoke/openssl.cnf)
        list(APPEND NET_TOOLS_DEPENDS ${CMAKE_BINARY_DIR}/openssl/openssl
            ${CMAKE_SOURCE_DIR}/tools/openssl-smoke/openssl.cnf)
    endif()
    if(EXISTS "${CMAKE_BINARY_DIR}/curl/curl")
        list(APPEND NET_TOOLS_INITRD_ENTRIES bin/curl:${CMAKE_BINARY_DIR}/curl/curl)
        list(APPEND NET_TOOLS_DEPENDS ${CMAKE_BINARY_DIR}/curl/curl)
    endif()
    # libdrm's probe of the render node (tools/build-libdrm.sh) and the C++
    # runtime's smoke test (tools/build-libcxx.sh).
    foreach(port_tool drm-probe cxx-smoke)
        if(EXISTS "${CMAKE_BINARY_DIR}/${port_tool}/${port_tool}")
            list(APPEND NET_TOOLS_INITRD_ENTRIES bin/${port_tool}:${CMAKE_BINARY_DIR}/${port_tool}/${port_tool})
            list(APPEND NET_TOOLS_DEPENDS ${CMAKE_BINARY_DIR}/${port_tool}/${port_tool})
        endif()
    endforeach()
    # Mesa (tools/build-mesa.sh): its libraries in /lib/mlibc, where it
    # looks for them, and the off-screen GL and Vulkan tests.
    set(MESA_RUNTIME_DIR ${CMAKE_BINARY_DIR}/mesa-root/initrd)
    if(EXISTS "${MESA_RUNTIME_DIR}/gl-offscreen")
        file(GLOB MESA_RUNTIME_LIBS RELATIVE ${MESA_RUNTIME_DIR} ${MESA_RUNTIME_DIR}/lib*.so*)
        foreach(mesa_lib ${MESA_RUNTIME_LIBS})
            list(APPEND NET_TOOLS_INITRD_ENTRIES lib/mlibc/${mesa_lib}:${MESA_RUNTIME_DIR}/${mesa_lib})
            list(APPEND NET_TOOLS_DEPENDS ${MESA_RUNTIME_DIR}/${mesa_lib})
        endforeach()
        foreach(mesa_test gl-offscreen vk-offscreen gl-window vk-window)
            list(APPEND NET_TOOLS_INITRD_ENTRIES bin/${mesa_test}:${MESA_RUNTIME_DIR}/${mesa_test})
            list(APPEND NET_TOOLS_DEPENDS ${MESA_RUNTIME_DIR}/${mesa_test})
        endforeach()
        # anv's manifest for the Vulkan loader: the kernel mounts the
        # initrd's vulkan/ at /etc/vulkan, so it is /etc/vulkan/icd.d/.
        set(MESA_ICD_JSON ${CMAKE_BINARY_DIR}/mesa-root/usr/share/vulkan/icd.d/intel_icd.x86_64.json)
        if(EXISTS "${MESA_ICD_JSON}")
            list(APPEND NET_TOOLS_INITRD_ENTRIES vulkan/icd.d/intel_icd.x86_64.json:${MESA_ICD_JSON})
            list(APPEND NET_TOOLS_DEPENDS ${MESA_ICD_JSON})
        endif()
    endif()
    # The Khronos Vulkan loader (tools/build-vulkan-loader.sh) and vk-probe,
    # which goes through it.
    set(VULKAN_LOADER_DIR ${CMAKE_BINARY_DIR}/vulkan-loader)
    if(EXISTS "${VULKAN_LOADER_DIR}/libvulkan.so.1")
        list(APPEND NET_TOOLS_INITRD_ENTRIES lib/mlibc/libvulkan.so.1:${VULKAN_LOADER_DIR}/libvulkan.so.1)
        list(APPEND NET_TOOLS_DEPENDS ${VULKAN_LOADER_DIR}/libvulkan.so.1)
        if(EXISTS "${VULKAN_LOADER_DIR}/vk-probe")
            list(APPEND NET_TOOLS_INITRD_ENTRIES bin/vk-probe:${VULKAN_LOADER_DIR}/vk-probe)
            list(APPEND NET_TOOLS_DEPENDS ${VULKAN_LOADER_DIR}/vk-probe)
        endif()
    endif()
    # The system FFmpeg (tools/build-ffmpeg.sh): H.264/H.265 with Vulkan Video,
    # whose libavcodec.so.N Ladybird opens; the ffmpeg command for checks.
    set(FFMPEG_DIR ${CMAKE_BINARY_DIR}/ffmpeg)
    if(EXISTS "${FFMPEG_DIR}/ffmpeg")
        file(GLOB FFMPEG_LIBS RELATIVE ${FFMPEG_DIR} ${FFMPEG_DIR}/lib*.so.*)
        foreach(ffmpeg_lib ${FFMPEG_LIBS})
            list(APPEND NET_TOOLS_INITRD_ENTRIES lib/mlibc/${ffmpeg_lib}:${FFMPEG_DIR}/${ffmpeg_lib})
            list(APPEND NET_TOOLS_DEPENDS ${FFMPEG_DIR}/${ffmpeg_lib})
        endforeach()
        list(APPEND NET_TOOLS_INITRD_ENTRIES bin/ffmpeg:${FFMPEG_DIR}/ffmpeg)
        list(APPEND NET_TOOLS_DEPENDS ${FFMPEG_DIR}/ffmpeg)
        # The screen recorder (Win+Alt+R): a capture session and audio-manager's
        # loopback into H.264/AAC MP4. Needs the encoders (tools/build-openh264.sh
        # before tools/build-ffmpeg.sh, which also copies the headers).
        if(EXISTS "${FFMPEG_DIR}/include/libavcodec/avcodec.h")
            set(SCREENREC_LIBS ${FFMPEG_DIR}/libavformat.so.63 ${FFMPEG_DIR}/libavcodec.so.63
                ${FFMPEG_DIR}/libswscale.so.10 ${FFMPEG_DIR}/libswresample.so.7 ${FFMPEG_DIR}/libavutil.so.61)
            add_custom_command(
                OUTPUT ${NET_TOOLS_DIR}/screenrec
                COMMAND ${CMAKE_COMMAND} -E make_directory ${NET_TOOLS_DIR}
                COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_CFLAGS} -I${FFMPEG_DIR}/include -c ${NET_TOOLS_SOURCE_DIR}/screenrec.c -o ${NET_TOOLS_DIR}/screenrec.o
                COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_LDFLAGS} -o ${NET_TOOLS_DIR}/screenrec ${NET_TOOLS_DIR}/screenrec.o ${SCREENREC_LIBS} -lc
                DEPENDS ${NET_TOOLS_SOURCE_DIR}/screenrec.c ${INSTANTOS_MLIBC_LIB_DIR}/libc.so ${SCREENREC_LIBS}
                COMMENT "Building screenrec against mlibc and FFmpeg"
                VERBATIM
            )
            list(APPEND NET_TOOLS_INITRD_ENTRIES bin/screenrec:${NET_TOOLS_DIR}/screenrec)
            list(APPEND NET_TOOLS_DEPENDS ${NET_TOOLS_DIR}/screenrec)
        endif()
        # The decode check and its clips (tools/video-test/make-clips.sh).
        list(APPEND NET_TOOLS_INITRD_ENTRIES bin/video-check:${CMAKE_SOURCE_DIR}/tools/video-test/video-check)
        foreach(clip h264.mp4 h265.mp4)
            if(EXISTS "${CMAKE_BINARY_DIR}/video-test/${clip}")
                list(APPEND NET_TOOLS_INITRD_ENTRIES lib/video-test/${clip}:${CMAKE_BINARY_DIR}/video-test/${clip})
            endif()
        endforeach()
    endif()
    # The runtime (the last four hold nothing themselves: programs name them).
    foreach(runtime_lib ld-instantos.so libc.so libm.so libdl.so libpthread.so librt.so)
        if(EXISTS "${INSTANTOS_MLIBC_LIB_DIR}/${runtime_lib}")
            list(APPEND NET_TOOLS_INITRD_ENTRIES lib/mlibc/${runtime_lib}:${INSTANTOS_MLIBC_LIB_DIR}/${runtime_lib})
        endif()
    endforeach()
    add_custom_target(net-tools DEPENDS ${NET_TOOLS_DEPENDS})
    message(STATUS "Building the network tools against mlibc")
else()
    message(STATUS "mlibc not built; skipping the network tools (run tools/build-mlibc.sh)")
endif()

# Optional NetSurf framebuffer browser. Produced by tools/build-netsurf*.sh
# (not by this CMake build), so it is bundled into the initrd only when the
# nsfb binary and its mlibc runtime + resources are present. NetSurf links
# against the mlibc shared libraries (incl. libm) and reads its resources from
# /netsurf/res (the path compiled in via NETSURF_FRAMEBUFFER_RESOURCES).
set(NETSURF_INITRD_ENTRIES "")
set(NETSURF_INITRD_DEPENDS "")
set(INSTANTOS_NETSURF_BINARY "${CMAKE_BINARY_DIR}/netsurf-port/netsurf-3.11/nsfb")
set(INSTANTOS_NETSURF_RES "${CMAKE_BINARY_DIR}/netsurf-port/netsurf-3.11/frontends/framebuffer/res")
if(EXISTS "${INSTANTOS_NETSURF_BINARY}" AND EXISTS "${INSTANTOS_MLIBC_LIB_DIR}/libc.so")
    list(APPEND NETSURF_INITRD_ENTRIES
        bin/nsfb:${INSTANTOS_NETSURF_BINARY}
        lib/mlibc/ld-instantos.so:${INSTANTOS_MLIBC_LIB_DIR}/ld-instantos.so
        lib/mlibc/libc.so:${INSTANTOS_MLIBC_LIB_DIR}/libc.so
        lib/mlibc/libm.so:${INSTANTOS_MLIBC_LIB_DIR}/libm.so
        lib/mlibc/libdl.so:${INSTANTOS_MLIBC_LIB_DIR}/libdl.so
        lib/mlibc/libpthread.so:${INSTANTOS_MLIBC_LIB_DIR}/libpthread.so
    )
    list(APPEND NETSURF_INITRD_DEPENDS
        ${INSTANTOS_NETSURF_BINARY}
        ${INSTANTOS_MLIBC_LIB_DIR}/libc.so
    )
    # /bin/netsurf: what the desktop's WEB button runs. Sizes the window to
    # the screen and execs nsfb on the compositor ("instant") surface.
    if(NET_TOOLS_CFLAGS)
        set(NETSURF_WRAPPER "${CMAKE_BINARY_DIR}/netsurf-wrapper/netsurf")
        set(NETSURF_WRAPPER_SRC "${CMAKE_SOURCE_DIR}/outside/iUserApps/netsurf/src/netsurf.c")
        add_custom_command(
            OUTPUT ${NETSURF_WRAPPER}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/netsurf-wrapper
            COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_CFLAGS} -c ${NETSURF_WRAPPER_SRC} -o ${NETSURF_WRAPPER}.o
            COMMAND ${CMAKE_C_COMPILER} ${NET_TOOLS_LDFLAGS} -o ${NETSURF_WRAPPER} ${NETSURF_WRAPPER}.o -lc
            DEPENDS ${NETSURF_WRAPPER_SRC} ${INSTANTOS_MLIBC_LIB_DIR}/libc.so
            COMMENT "Building the netsurf launcher against mlibc"
            VERBATIM
        )
        add_custom_target(netsurf-wrapper DEPENDS ${NETSURF_WRAPPER})
        # The NetSurf bundle (plans/layout.md); /bin/netsurf is its old name (a
        # kernel alias).
        list(APPEND NETSURF_INITRD_ENTRIES
            Apps/NetSurf/netsurf.app:${NETSURF_WRAPPER}
            Apps/NetSurf/app.json:${CMAKE_SOURCE_DIR}/outside/iUserApps/netsurf/app.json
            Apps/NetSurf/netsurf.svg:${CMAKE_SOURCE_DIR}/assets/icons/globe.svg)
        list(APPEND NETSURF_INITRD_DEPENDS ${CMAKE_SOURCE_DIR}/outside/iUserApps/netsurf/app.json)
        list(APPEND NETSURF_INITRD_DEPENDS ${NETSURF_WRAPPER})
    endif()
    # Bundle the NetSurf resource tree under /netsurf/res preserving structure.
    # FOLLOW_SYMLINKS is required: NetSurf ships many top-level resources
    # (default.css, welcome.html, netsurf.png, ...) as symlinks into the shared
    # resources/ tree. Without following them the browser boots without its
    # stylesheets/images and the welcome page fails to load.
    file(GLOB_RECURSE NETSURF_RES_FILES FOLLOW_SYMLINKS "${INSTANTOS_NETSURF_RES}/*")
    foreach(res_file ${NETSURF_RES_FILES})
        if(IS_DIRECTORY "${res_file}")
            continue()
        endif()
        # Resolve symlinks so the initrd entry carries the real file contents.
        get_filename_component(res_real "${res_file}" REALPATH)
        if(NOT EXISTS "${res_real}" OR IS_DIRECTORY "${res_real}")
            continue()
        endif()
        file(RELATIVE_PATH res_rel "${INSTANTOS_NETSURF_RES}" "${res_file}")
        list(APPEND NETSURF_INITRD_ENTRIES "netsurf/res/${res_rel}:${res_real}")
        list(APPEND NETSURF_INITRD_DEPENDS "${res_real}")
    endforeach()
    message(STATUS "Bundling NetSurf framebuffer browser into initrd")
else()
    message(STATUS "NetSurf artifacts not found; skipping (run tools/build-netsurf*.sh)")
endif()

# CA certificate bundle for TLS (https://): the kernel mounts the initrd's
# ssl/ subtree at /etc/ssl, so it is /etc/ssl/certs/ca-certificates.crt, the
# default bundle of curl (tools/build-curl.sh). Only bundled when fetched (run
# tools/fetch-cacert.sh).
set(INSTANTOS_CACERT "${CMAKE_BINARY_DIR}/cacert/cacert.pem")
if(EXISTS "${INSTANTOS_CACERT}")
    list(APPEND NETSURF_INITRD_ENTRIES "ssl/certs/ca-certificates.crt:${INSTANTOS_CACERT}")
    list(APPEND NETSURF_INITRD_ENTRIES "ssl/cert.pem:${INSTANTOS_CACERT}")   # OpenSSL's default
    list(APPEND NETSURF_INITRD_DEPENDS "${INSTANTOS_CACERT}")
    message(STATUS "Bundling CA certificate bundle into initrd (/etc/ssl/certs/ca-certificates.crt)")
else()
    message(STATUS "CA bundle not found; https:// will fail cert validation (run tools/fetch-cacert.sh)")
endif()

# The fallback fonts (Noto: symbols, mathematics, emoji, Chinese, Japanese and
# Korean ...; tools/fetch-fonts.sh puts them in build/fonts): what the UI
# library draws the characters with that Inter and JetBrains Mono lack. Only
# in the system image, not in the installed system's small boot INITRD.
set(FONT_INITRD_ENTRIES "")
file(GLOB INSTANTOS_EXTRA_FONTS "${CMAKE_BINARY_DIR}/fonts/Noto*")
foreach(font ${INSTANTOS_EXTRA_FONTS})
    get_filename_component(font_name "${font}" NAME)
    list(APPEND FONT_INITRD_ENTRIES "System/Assets/fonts/${font_name}:${font}")
endforeach()
if(FONT_INITRD_ENTRIES)
    list(LENGTH FONT_INITRD_ENTRIES font_count)
    message(STATUS "Bundling ${font_count} fallback font files into initrd (/System/Assets/fonts)")
else()
    message(STATUS "Fallback fonts not found; text beyond Latin, Greek and Cyrillic shows as boxes (run tools/fetch-fonts.sh)")
endif()

# Firmware for the Linux drivers in the image (tools/linux-port/fetch-firmware.sh
# puts the pinned linux-firmware files in build/firmware): /System/Firmware,
# where the layer's request_firmware looks, licences included.
set(FIRMWARE_INITRD_ENTRIES "")
file(GLOB_RECURSE INSTANTOS_FIRMWARE_FILES "${CMAKE_BINARY_DIR}/firmware/*")
foreach(fw ${INSTANTOS_FIRMWARE_FILES})
    if(fw MATCHES "\\.part$")
        continue()
    endif()
    file(RELATIVE_PATH fw_rel "${CMAKE_BINARY_DIR}/firmware" "${fw}")
    list(APPEND FIRMWARE_INITRD_ENTRIES "System/Firmware/${fw_rel}:${fw}")
endforeach()
if(FIRMWARE_INITRD_ENTRIES)
    list(LENGTH FIRMWARE_INITRD_ENTRIES fw_count)
    message(STATUS "Bundling ${fw_count} firmware files into initrd (/System/Firmware)")
else()
    message(STATUS "Driver firmware not found; tg3's older chips will not start (run tools/linux-port/fetch-firmware.sh)")
endif()

# The line icons base programs share (CLAUDE.md "Base program style"):
# white 24-unit SVGs that apps tint, in /System/Assets/icons.
file(GLOB INSTANTOS_ICON_FILES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/assets/icons/*.svg)
set(ICON_INITRD_ENTRIES)
foreach(icon ${INSTANTOS_ICON_FILES})
    get_filename_component(icon_name ${icon} NAME)
    list(APPEND ICON_INITRD_ENTRIES "System/Assets/icons/${icon_name}:${icon}")
endforeach()

# The time zones Settings offers (tools/gen-zoneinfo.sh), for programs' local
# time: /System/Assets/zoneinfo, also /usr/share/zoneinfo (fs/layout).
file(GLOB_RECURSE INSTANTOS_ZONE_FILES CONFIGURE_DEPENDS RELATIVE ${CMAKE_SOURCE_DIR}/assets/zoneinfo
     ${CMAKE_SOURCE_DIR}/assets/zoneinfo/*)
foreach(zone ${INSTANTOS_ZONE_FILES})
    list(APPEND ICON_INITRD_ENTRIES "System/Assets/zoneinfo/${zone}:${CMAKE_SOURCE_DIR}/assets/zoneinfo/${zone}")
endforeach()

# The desktop apps as bundles (plans/layout.md): /Apps/<Name>/ holds app.json,
# the program as <name>.app and its icon. /bin/<program> is the old name of
# each (a kernel alias, fs/layout/layout.cpp).
set(APP_BUNDLE_ENTRIES)
set(APP_BUNDLE_DEPENDS)
foreach(bundle "Terminal terminal terminal terminal"
               "Files files file-browser folder"
               "Wallpapers wallpapers background-switcher image"
               "Cube cube cube cube"
               "Tiles tiles tiles tiles"
               "Notepad notepad notepad file-text"
               "TaskManager taskmgr task-manager activity"
               "Settings settings settings settings"
               "Store store store package"
               "Music music music music"
               "Photos photos photos image"
               "Notes notes notes notepad"
               "Calendar calendar calendar calendar"
               "Calculator calculator calculator calculator"
               "Clock clock clock clock"
               "Mail mail mail mail"
               "Weather weather weather cloud-sun"
               "Installer installer installer download")
    separate_arguments(bundle)
    list(GET bundle 0 bundle_name)
    list(GET bundle 1 bundle_file)
    list(GET bundle 2 bundle_target)
    list(GET bundle 3 bundle_icon)
    set(bundle_json ${CMAKE_SOURCE_DIR}/outside/iUserApps/${bundle_target}/app.json)
    list(APPEND APP_BUNDLE_ENTRIES
        Apps/${bundle_name}/app.json:${bundle_json}
        Apps/${bundle_name}/${bundle_file}.app:${CMAKE_BINARY_DIR}/${bundle_target}
        Apps/${bundle_name}/${bundle_file}.svg:${CMAKE_SOURCE_DIR}/assets/icons/${bundle_icon}.svg)
    list(APPEND APP_BUNDLE_DEPENDS ${bundle_json})
endforeach()
# Ubuntu: the Terminal under another name, which runs /Linux/bin/bash.
list(APPEND APP_BUNDLE_ENTRIES
    Apps/Ubuntu/app.json:${CMAKE_SOURCE_DIR}/outside/iUserApps/terminal/ubuntu.json
    Apps/Ubuntu/ubuntu.app:${CMAKE_BINARY_DIR}/terminal
    Apps/Ubuntu/ubuntu.svg:${CMAKE_SOURCE_DIR}/assets/icons/terminal.svg)
list(APPEND APP_BUNDLE_DEPENDS ${CMAKE_SOURCE_DIR}/outside/iUserApps/terminal/ubuntu.json)

# The theme files: each one's source is a compiled-in copy in the UI library
# (Zandex is the default the library falls back to), so the two cannot
# drift; the file is what users read.
function(instantos_theme_file name tag out_var)
    set(source ${CMAKE_SOURCE_DIR}/outside/iUserApps/outside/ilibcxx/src/ui/theme_${tag}.inc)
    set(file ${CMAKE_BINARY_DIR}/themes/${name}.json)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${source})
    file(READ ${source} text)
    # Between the first line, R"tag(, and the last, )tag".
    string(FIND "${text}" "\n" first)
    string(FIND "${text}" ")${tag}\"" last REVERSE)
    math(EXPR first "${first} + 1")
    math(EXPR length "${last} - ${first}")
    string(SUBSTRING "${text}" ${first} ${length} text)
    file(WRITE ${file}.new "${text}")
    file(COPY_FILE ${file}.new ${file} ONLY_IF_DIFFERENT)
    set(${out_var} ${file} PARENT_SCOPE)
endfunction()
instantos_theme_file(Zandex zandex ZANDEX_THEME_FILE)
instantos_theme_file(Aster aster ASTER_THEME_FILE)

# What an installed system boots with (the installer copies these to the EFI
# system partition's \EFI\InstantOS): iboot, the kernel and a small INITRD
# holding only what an installed root does not (ssl/, vulkan/: main.cpp
# mounts them at /etc). They are in the initrd as /System/Boot.
set(BOOT_INITRD_IMG ${CMAKE_BINARY_DIR}/boot-initrd.img)
# The native C library (plans/native-toolchain.md, tools/build-zandex-libc.sh):
# native programs' libraries live in /System/Libraries, which their namespace
# shows, with the loader the native toolchain names (ld-zandex.so).
set(ZANDEX_LIBC_DIR "${CMAKE_BINARY_DIR}/zandex-root/lib")
if(EXISTS "${ZANDEX_LIBC_DIR}/libc.so" AND EXISTS "${ZANDEX_LIBC_DIR}/ld-zandex.so")
    foreach(lib ld-zandex.so libc.so libm.so libdl.so libpthread.so librt.so libutil.so libresolv.so)
        if(EXISTS "${ZANDEX_LIBC_DIR}/${lib}")
            list(APPEND NETSURF_INITRD_ENTRIES System/Libraries/${lib}:${ZANDEX_LIBC_DIR}/${lib})
            list(APPEND NETSURF_INITRD_DEPENDS ${ZANDEX_LIBC_DIR}/${lib})
        endif()
    endforeach()
endif()
# The C++ runtimes of the cross clang (tools/build-zandex-runtimes.sh, copied from hippo).
set(ZANDEX_CXX_DIR "${CMAKE_BINARY_DIR}/zandex-cxx")
foreach(lib libc++.so.1 libc++abi.so.1 libunwind.so.1)
    if(EXISTS "${ZANDEX_CXX_DIR}/${lib}")
        list(APPEND NETSURF_INITRD_ENTRIES System/Libraries/${lib}:${ZANDEX_CXX_DIR}/${lib})
        list(APPEND NETSURF_INITRD_DEPENDS ${ZANDEX_CXX_DIR}/${lib})
    endif()
endforeach()

set(BOOT_INITRD_ENTRIES ${NET_TOOLS_INITRD_ENTRIES} ${NETSURF_INITRD_ENTRIES})
list(FILTER BOOT_INITRD_ENTRIES INCLUDE REGEX "^(ssl|vulkan)/")
set(BOOT_INITRD_DEPENDS)
foreach(entry IN LISTS BOOT_INITRD_ENTRIES)
    string(FIND "${entry}" ":" colon)
    math(EXPR colon "${colon} + 1")
    string(SUBSTRING "${entry}" ${colon} -1 host)
    list(APPEND BOOT_INITRD_DEPENDS ${host})
endforeach()
if(NOT BOOT_INITRD_ENTRIES)
    # mkInitrd wants an entry: a note saying what this is.
    file(WRITE ${CMAKE_BINARY_DIR}/boot-initrd-readme.txt "The INITRD of an installed InstantOS: its root has the rest.\n")
    set(BOOT_INITRD_ENTRIES readme.txt:${CMAKE_BINARY_DIR}/boot-initrd-readme.txt)
endif()
add_custom_command(
    OUTPUT ${BOOT_INITRD_IMG}
    COMMAND ${MKINITRD_EXE} ${BOOT_INITRD_IMG} ${BOOT_INITRD_ENTRIES}
    DEPENDS mkInitrd_proj ${BOOT_INITRD_DEPENDS}
    VERBATIM
)
add_custom_target(boot_initrd DEPENDS ${BOOT_INITRD_IMG})

# The system's version (/System/version) and manifest (/System/manifest: every
# file of the tree by SHA-256, what the update service compares; written by
# tools/update/make-manifest.py when the initrd is packed). CI sets
# ZANDEX_VERSION (0.1.0-alpha.N) and ZANDEX_CHANNEL in the environment.
if(DEFINED ENV{ZANDEX_VERSION})
    set(ZANDEX_VERSION "$ENV{ZANDEX_VERSION}" CACHE STRING "the system's version" FORCE)
elseif(NOT DEFINED ZANDEX_VERSION)
    set(ZANDEX_VERSION "0.1.0-dev" CACHE STRING "the system's version")
endif()
if(DEFINED ENV{ZANDEX_CHANNEL})
    set(ZANDEX_CHANNEL "$ENV{ZANDEX_CHANNEL}" CACHE STRING "the system's update channel" FORCE)
elseif(NOT DEFINED ZANDEX_CHANNEL)
    set(ZANDEX_CHANNEL "alpha" CACHE STRING "the system's update channel")
endif()
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/system-version
    CONTENT "version=${ZANDEX_VERSION}\nchannel=${ZANDEX_CHANNEL}\n" @ONLY)
set(SYSTEM_MANIFEST ${CMAKE_BINARY_DIR}/system-manifest)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Every initrd entry. Also written to build/initrd-entries.txt, one per line,
# so test images (tools/run-netsurf-suite.sh) can start from the real system.
set(INSTANTOS_INITRD_ENTRIES
        ${IDRV_INITRD_ENTRIES}
        bin/input-manager:${CMAKE_BINARY_DIR}/input-manager
        ${APP_BUNDLE_ENTRIES}
        bin/ui-demo:${CMAKE_BINARY_DIR}/ui-demo
        bin/graphics-compositor:${INSTANTOS_COMPOSITOR_BINARY}
        bin/storage-manager:${CMAKE_BINARY_DIR}/storage-manager
        bin/log-saver:${CMAKE_BINARY_DIR}/log-saver
        bin/gpu-test:${CMAKE_BINARY_DIR}/gpu-test
        bin/reboot:${CMAKE_BINARY_DIR}/reboot
        bin/poweroff:${CMAKE_BINARY_DIR}/reboot
        bin/process-manager:${CMAKE_BINARY_DIR}/process-manager
        bin/network-manager:${CMAKE_BINARY_DIR}/network-manager
        bin/font-manager:${CMAKE_BINARY_DIR}/font-manager
        bin/audio-manager:${CMAKE_BINARY_DIR}/audio-manager
        bin/play:${CMAKE_BINARY_DIR}/play
        bin/audioctl:${CMAKE_BINARY_DIR}/audioctl
        bin/clip:${CMAKE_BINARY_DIR}/clip
        bin/settings-manager:${CMAKE_BINARY_DIR}/settings-manager
        bin/setting:${CMAKE_BINARY_DIR}/setting
        bin/notify:${CMAKE_BINARY_DIR}/notify
        bin/file-chooser:${CMAKE_BINARY_DIR}/file-chooser
        bin/message-box:${CMAKE_BINARY_DIR}/message-box
        bin/welcome:${CMAKE_BINARY_DIR}/welcome
        bin/runas:${CMAKE_BINARY_DIR}/runas
        bin/session-manager:${CMAKE_BINARY_DIR}/session-manager
        bin/login:${CMAKE_BINARY_DIR}/login
        bin/net-smoke:${CMAKE_BINARY_DIR}/net-smoke
        ${TCC_INITRD_ENTRIES}
        System/Assets/fonts/JetBrainsMono-Regular.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/JetBrainsMono-Regular.ttf
        System/Assets/fonts/JetBrainsMono-Medium.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/JetBrainsMono-Medium.ttf
        System/Assets/fonts/Inter-Regular.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/Inter-Regular.ttf
        System/Assets/fonts/Inter-Medium.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/Inter-Medium.ttf
        System/Assets/fonts/Inter-SemiBold.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/Inter-SemiBold.ttf
        System/Themes/Zandex.json:${ZANDEX_THEME_FILE}
        System/Themes/Aster.json:${ASTER_THEME_FILE}
        System/Assets/fonts/StackSansNotch-Bold.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/StackSansNotch-Bold.ttf
        System/Assets/fonts/StackSansNotch-SemiBold.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/StackSansNotch-SemiBold.ttf
        System/Assets/fonts/StackSansNotch-Regular.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/StackSansNotch-Regular.ttf
        System/Assets/fonts/StackSansNotch-ExtraLight.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/StackSansNotch-ExtraLight.ttf
        System/Assets/fonts/StackSansText-Regular.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/StackSansText-Regular.ttf
        System/Assets/fonts/StackSansText-Medium.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/StackSansText-Medium.ttf
        System/Assets/fonts/StackSansText-SemiBold.ttf:${CMAKE_SOURCE_DIR}/assets/fonts/StackSansText-SemiBold.ttf
        System/Assets/cursors/default.png:${CMAKE_SOURCE_DIR}/assets/cursors/default.png
        System/Assets/images/InstantOS_sapph.png:${CMAKE_SOURCE_DIR}/assets/images/InstantOS_sapph.png
        System/Assets/backgrounds/zandex-orbit-light.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-orbit-light.png
        System/Assets/backgrounds/zandex-orbit-dark.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-orbit-dark.png
        System/Assets/backgrounds/zandex-tide-light.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-tide-light.png
        System/Assets/backgrounds/zandex-tide-dark.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-tide-dark.png
        System/Assets/backgrounds/zandex-horizon-light.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-horizon-light.png
        System/Assets/backgrounds/zandex-horizon-dark.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-horizon-dark.png
        System/Assets/backgrounds/zandex-stack-light.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-stack-light.png
        System/Assets/backgrounds/zandex-stack-dark.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-stack-dark.png
        System/Assets/backgrounds/zandex-arcs-light.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-arcs-light.png
        System/Assets/backgrounds/zandex-arcs-dark.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-arcs-dark.png
        System/Assets/backgrounds/zandex-pebbles-light.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-pebbles-light.png
        System/Assets/backgrounds/zandex-pebbles-dark.png:${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-pebbles-dark.png
        bin/kernel.map:${CMAKE_BINARY_DIR}/kernel.map
        System/Boot/iboot.efi:${CMAKE_BINARY_DIR}/BOOTX64.EFI
        System/Boot/kernel.efi:${CMAKE_BINARY_DIR}/INSTANTOS.EFI
        System/Boot/initrd:${BOOT_INITRD_IMG}
        System/version:${CMAKE_BINARY_DIR}/system-version
        System/manifest:${SYSTEM_MANIFEST}
        lib/ld-instantos.so:${CMAKE_BINARY_DIR}/ld-instantos.so
        lib/libinstant.so:${CMAKE_BINARY_DIR}/libinstant.so
        lib/libm.so.6:${CMAKE_BINARY_DIR}/libinstant.so
        ${BASH_INITRD_ENTRIES}
        ${NET_TOOLS_INITRD_ENTRIES}
        ${NETSURF_INITRD_ENTRIES}
        ${FONT_INITRD_ENTRIES}
        ${FIRMWARE_INITRD_ENTRIES}
        ${ICON_INITRD_ENTRIES}
)
string(REPLACE ";" "\n" INSTANTOS_INITRD_ENTRY_LINES "${INSTANTOS_INITRD_ENTRIES}")
file(WRITE "${CMAKE_BINARY_DIR}/initrd-entries.txt" "${INSTANTOS_INITRD_ENTRY_LINES}\n")

add_custom_command(
    OUTPUT ${INITRD_IMG}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/update/make-manifest.py
        ${CMAKE_BINARY_DIR}/initrd-entries.txt ${CMAKE_BINARY_DIR}/system-version ${SYSTEM_MANIFEST}
    COMMAND ${MKINITRD_EXE}
        ${INITRD_IMG}
        ${INSTANTOS_INITRD_ENTRIES}
    DEPENDS mkInitrd_proj INSTANTOS.EFI BOOTX64.EFI ${BOOT_INITRD_IMG} ${CMAKE_BINARY_DIR}/system-version ${CMAKE_SOURCE_DIR}/tools/update/make-manifest.py cube tiles ui-demo notepad task-manager settings store music photos notes calendar calculator clock mail weather installer welcome input-manager graphics-compositor storage-manager log-saver gpu-test reboot process-manager network-manager font-manager audio-manager play audioctl clip file-chooser message-box settings-manager setting notify runas session-manager login background-switcher file-browser terminal net-smoke ld-instantos ilibcxx ${TCC_INITRD_DEPENDS} ${CMAKE_SOURCE_DIR}/assets/fonts/JetBrainsMono-Regular.ttf ${CMAKE_SOURCE_DIR}/assets/fonts/JetBrainsMono-Medium.ttf ${CMAKE_SOURCE_DIR}/assets/fonts/Inter-Regular.ttf ${CMAKE_SOURCE_DIR}/assets/fonts/Inter-Medium.ttf ${CMAKE_SOURCE_DIR}/assets/fonts/Inter-SemiBold.ttf ${ZANDEX_THEME_FILE} ${ASTER_THEME_FILE} ${CMAKE_SOURCE_DIR}/assets/fonts/StackSansNotch-Bold.ttf ${CMAKE_SOURCE_DIR}/assets/fonts/StackSansNotch-SemiBold.ttf ${CMAKE_SOURCE_DIR}/assets/fonts/StackSansNotch-Regular.ttf ${CMAKE_SOURCE_DIR}/assets/fonts/StackSansNotch-ExtraLight.ttf ${CMAKE_SOURCE_DIR}/assets/fonts/StackSansText-Regular.ttf ${CMAKE_SOURCE_DIR}/assets/fonts/StackSansText-Medium.ttf ${CMAKE_SOURCE_DIR}/assets/fonts/StackSansText-SemiBold.ttf ${CMAKE_SOURCE_DIR}/assets/cursors/default.png ${CMAKE_SOURCE_DIR}/assets/images/InstantOS_sapph.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-orbit-light.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-orbit-dark.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-tide-light.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-tide-dark.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-horizon-light.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-horizon-dark.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-stack-light.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-stack-dark.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-arcs-light.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-arcs-dark.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-pebbles-light.png ${CMAKE_SOURCE_DIR}/assets/backgrounds/zandex-pebbles-dark.png ${BASH_INITRD_DEPENDS} ${NET_TOOLS_DEPENDS} ${NETSURF_INITRD_DEPENDS} ${INSTANTOS_ICON_FILES} ${COMPOSITOR_MLIBC_DEPENDS} ${IDRV_INITRD_DEPENDS} ${APP_BUNDLE_DEPENDS}
    VERBATIM
)

add_custom_target(make_initrd ALL DEPENDS ${INITRD_IMG})
add_dependencies(make_initrd INSTANTOS.EFI BOOTX64.EFI boot_initrd input-manager graphics-compositor storage-manager log-saver gpu-test reboot process-manager network-manager font-manager audio-manager play audioctl clip file-chooser message-box settings-manager setting notify runas session-manager login background-switcher file-browser terminal cube tiles ui-demo notepad task-manager settings store music photos notes calendar calculator clock mail weather installer welcome net-smoke ld-instantos ilibcxx)

add_subdirectory(outside/iboot)

file(GLOB_RECURSE INSTANTOS_SOURCES
    CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.asm
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp
)

function(configure_instantos_kernel target_name map_name)
    target_link_libraries(${target_name} PRIVATE
        iboot::headers
    )

    target_include_directories(${target_name} PRIVATE
        include
    )

    target_compile_options(${target_name} PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:${BASE_CXX_FLAGS}>
        $<$<COMPILE_LANGUAGE:CXX>:${UEFI_CXX_FLAGS}>
        $<$<COMPILE_LANGUAGE:CXX>:${SIZE_CXX_FLAGS}>
    )

    target_link_options(${target_name} PRIVATE
        ${SIZE_LINK_OPTIONS}
        -Wl,/Map:${map_name}
    )

    target_link_options(${target_name} PRIVATE
        ${EFI_LINK_OPTIONS}
        -Wl,-subsystem:efi_application
        -Wl,-entry:InstantOS
    )

    set_target_properties(${target_name} PROPERTIES SUFFIX "")
endfunction()

add_executable(INSTANTOS.EFI ${INSTANTOS_SOURCES})
configure_instantos_kernel(INSTANTOS.EFI kernel.map)
target_compile_definitions(INSTANTOS.EFI PRIVATE $<$<CONFIG:Debug>:INSTANTOS_DEBUG=0>)

add_executable(INSTANTOS_INPUT_PROBE.EFI ${INSTANTOS_SOURCES})
configure_instantos_kernel(INSTANTOS_INPUT_PROBE.EFI kernel.input_probe.map)
target_compile_definitions(INSTANTOS_INPUT_PROBE.EFI PRIVATE INPUT_PROBE_ONLY=1)

# =========================
# ISO staging
# =========================
# build/iso/EFI/BOOT holds the boot files as they are (what the install
# scripts copy to a PC, uncompressed); the ISO itself is only the El Torito
# boot image in build/iso-image, whose INITRD is LZ4-packed (tools/initrd-pack;
# iboot unpacks it), each file stored once.
set(ISO_ROOT ${CMAKE_BINARY_DIR}/iso)
set(ISO_EFI_DIR ${ISO_ROOT}/EFI/BOOT)
set(ISO_IMAGE_ROOT ${CMAKE_BINARY_DIR}/iso-image)
set(EFI_IMG ${ISO_IMAGE_ROOT}/EFI/BOOT/efiboot.img)
set(LZ4PACK ${CMAKE_BINARY_DIR}/lz4pack)
set(INITRD_PACKED ${CMAKE_BINARY_DIR}/INITRD.lz4)
set(INPUT_PROBE_ISO_ROOT ${CMAKE_BINARY_DIR}/iso-input-probe)
set(INPUT_PROBE_ISO_EFI_DIR ${INPUT_PROBE_ISO_ROOT}/EFI/BOOT)
set(INPUT_PROBE_EFI_IMG ${INPUT_PROBE_ISO_EFI_DIR}/efiboot.img)

add_custom_target(copy ALL
    DEPENDS BOOTX64.EFI INSTANTOS.EFI make_initrd ${INITRD_IMG}
    COMMAND ${CMAKE_COMMAND} -E make_directory "${ISO_EFI_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_BINARY_DIR}/BOOTX64.EFI" "${ISO_EFI_DIR}/BOOTX64.EFI"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_BINARY_DIR}/INSTANTOS.EFI" "${ISO_EFI_DIR}/INSTANTOS.EFI"
    COMMAND ${CMAKE_COMMAND} -E copy "${INITRD_IMG}" "${ISO_EFI_DIR}/INITRD"
)

add_custom_command(
    OUTPUT ${LZ4PACK}
    COMMAND cc -O2 -o ${LZ4PACK} ${CMAKE_SOURCE_DIR}/tools/initrd-pack/lz4pack.c
    DEPENDS ${CMAKE_SOURCE_DIR}/tools/initrd-pack/lz4pack.c
    VERBATIM
)

add_custom_command(
    OUTPUT ${INITRD_PACKED}
    COMMAND ${LZ4PACK} ${INITRD_IMG} ${INITRD_PACKED}
    DEPENDS ${LZ4PACK} make_initrd ${INITRD_IMG}
    VERBATIM
)

add_custom_command(
    OUTPUT ${EFI_IMG}
    COMMAND ${CMAKE_COMMAND} -E remove -f ${ISO_EFI_DIR}/efiboot.img
    COMMAND bash ${CMAKE_SOURCE_DIR}/tools/initrd-pack/make-efiboot.sh
            ${EFI_IMG} ${CMAKE_BINARY_DIR}/BOOTX64.EFI ${CMAKE_BINARY_DIR}/INSTANTOS.EFI ${INITRD_PACKED}
    DEPENDS BOOTX64.EFI INSTANTOS.EFI ${INITRD_PACKED} ${CMAKE_SOURCE_DIR}/tools/initrd-pack/make-efiboot.sh
    VERBATIM
)

add_custom_target(input_probe_copy
    DEPENDS BOOTX64.EFI INSTANTOS_INPUT_PROBE.EFI
    COMMAND ${CMAKE_COMMAND} -E make_directory "${INPUT_PROBE_ISO_EFI_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_BINARY_DIR}/BOOTX64.EFI" "${INPUT_PROBE_ISO_EFI_DIR}/BOOTX64.EFI"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_BINARY_DIR}/INSTANTOS_INPUT_PROBE.EFI" "${INPUT_PROBE_ISO_EFI_DIR}/INSTANTOS.EFI"
)

add_custom_command(
    OUTPUT ${INPUT_PROBE_EFI_IMG}
    COMMAND ${CMAKE_COMMAND} -E make_directory "${INPUT_PROBE_ISO_EFI_DIR}"
    COMMAND dd if=/dev/zero of=${INPUT_PROBE_EFI_IMG} bs=1M count=48

    COMMAND mformat -i ${INPUT_PROBE_EFI_IMG} ::

    COMMAND mmd -i ${INPUT_PROBE_EFI_IMG} ::/EFI
    COMMAND mmd -i ${INPUT_PROBE_EFI_IMG} ::/EFI/BOOT

    COMMAND mcopy -i ${INPUT_PROBE_EFI_IMG}
            ${CMAKE_BINARY_DIR}/BOOTX64.EFI
            ::/EFI/BOOT/BOOTX64.EFI
    COMMAND mcopy -i ${INPUT_PROBE_EFI_IMG}
            ${CMAKE_BINARY_DIR}/INSTANTOS_INPUT_PROBE.EFI
            ::/EFI/BOOT/INSTANTOS.EFI

    DEPENDS BOOTX64.EFI INSTANTOS_INPUT_PROBE.EFI
    VERBATIM
)

# =========================
# ISO generation
# =========================
if(WIN32)
    add_custom_target(iso
        DEPENDS copy ${EFI_IMG}
        COMMAND oscdimg.exe
            -m -o -u2 -udfver102
            -bootdata:1#pEF,e,b${EFI_IMG}
            ${ISO_IMAGE_ROOT}
            ${CMAKE_BINARY_DIR}/iboot.iso
    )
    add_custom_target(input_probe_iso
        DEPENDS input_probe_copy ${INPUT_PROBE_EFI_IMG}
        COMMAND oscdimg.exe
            -m -o -u2 -udfver102
            -bootdata:1#pEF,e,b${INPUT_PROBE_EFI_IMG}
            ${INPUT_PROBE_ISO_ROOT}
            ${CMAKE_BINARY_DIR}/input-probe.iso
    )
else()
    add_custom_target(iso
        DEPENDS copy ${EFI_IMG}
        COMMAND xorriso -as mkisofs
            -R -J -joliet-long
            -iso-level 3
            -eltorito-alt-boot
            -e EFI/BOOT/efiboot.img
            -no-emul-boot
            -o ${CMAKE_BINARY_DIR}/iboot.iso
            ${ISO_IMAGE_ROOT}
    )
    add_custom_target(input_probe_iso
        DEPENDS input_probe_copy ${INPUT_PROBE_EFI_IMG}
        COMMAND xorriso -as mkisofs
            -R -J -joliet-long
            -iso-level 3
            -eltorito-alt-boot
            -e EFI/BOOT/efiboot.img
            -no-emul-boot
            -o ${CMAKE_BINARY_DIR}/input-probe.iso
            ${INPUT_PROBE_ISO_ROOT}
    )
endif()
