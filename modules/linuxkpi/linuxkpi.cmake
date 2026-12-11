# The Linux driver layer (plans/linux-drivers.md): Linux driver sources built
# unchanged into .idrv modules over modules/linuxkpi. The Linux sources come
# from tools/linux-port/fetch-linux.sh (build/linux-src/linux-<version>); a
# module whose sources are missing is skipped with a note.
set(LKPI_LINUX_VERSION 6.12.121)
set(LKPI_LINUX_SRC ${CMAKE_BINARY_DIR}/linux-src/linux-${LKPI_LINUX_VERSION} CACHE PATH
    "Linux source tree for the Linux driver layer")
set(LKPI_DIR ${CMAKE_SOURCE_DIR}/modules/linuxkpi)
file(GLOB LKPI_SOURCES CONFIGURE_DEPENDS ${LKPI_DIR}/src/*.c)
set(LKPI_C_FLAGS
    --target=x86_64-pc-cygwin
    -std=gnu11
    -ffreestanding
    -nostdlibinc
    -fno-stack-protector
    -fno-strict-aliasing
    -fno-common
    -mno-red-zone
    -mno-stack-arg-probe
    -fno-asynchronous-unwind-tables
    -Oz
    -ffunction-sections
    -fdata-sections
    -Wno-unused-parameter
    -Wno-sign-compare
    -Wno-pointer-sign
    -Wno-gnu-variable-sized-type-not-at-end
    -Wno-address-of-packed-member
    -Wno-microsoft-anon-tag
    -Wno-incompatible-pointer-types-discards-qualifiers
    -Wno-unused-function
    -Wno-unused-variable
    -Wno-unused-but-set-variable
    -Wno-format
    -Wno-macro-redefined
    -Wno-int-conversion
    -include ${LKPI_DIR}/include/lkpi/prelude.h
    -DIDRV_BUILDING_MODULE=1
)

# add_linux_module(name [TEST] [NETLINK] [WIRELESS] LINUX file.c... [SOURCES glue.c...] [DEFINES ...])
# NETLINK: with generic netlink (Linux's lib/nlattr.c and src/netlink).
# WIRELESS: with the crypto transforms (src/wireless, on Linux's lib/crypto).
# TEST: built into build/drivers-test (the test images' /lib/idrv-test, the
# disk's /drivers with IDRV_ON_DISK=1), not the system image. The others go to
# /System/Drivers, where the boot scan loads linux-* modules after the native
# ones, so a device both know stays with the native module.
function(add_linux_module name)
    cmake_parse_arguments(L "TEST;NETLINK;WIRELESS" "" "LINUX;SOURCES;DEFINES" ${ARGN})
    set(linux_files)
    set(extra_sources)
    if(L_NETLINK)
        list(APPEND L_LINUX lib/nlattr.c)
        file(GLOB extra_sources CONFIGURE_DEPENDS ${LKPI_DIR}/src/netlink/*.c)
    endif()
    if(L_WIRELESS)
        list(APPEND L_LINUX lib/crypto/aes.c lib/crypto/utils.c lib/crypto/arc4.c)
        file(GLOB wireless_sources CONFIGURE_DEPENDS ${LKPI_DIR}/src/wireless/*.c)
        list(APPEND extra_sources ${wireless_sources})
    endif()
    foreach(f ${L_LINUX})
        if(NOT EXISTS ${LKPI_LINUX_SRC}/${f})
            message(STATUS "Linux driver module ${name}: ${LKPI_LINUX_SRC}/${f} missing "
                           "(tools/linux-port/fetch-linux.sh), skipped")
            return()
        endif()
        list(APPEND linux_files ${LKPI_LINUX_SRC}/${f})
    endforeach()
    set(obj ${name}_lkpi_obj)
    add_library(${obj} OBJECT ${LKPI_SOURCES} ${extra_sources} ${linux_files} ${L_SOURCES})
    string(REPLACE "linux-" "" modname ${name})
    target_compile_options(${obj} PRIVATE ${LKPI_C_FLAGS} "-DKBUILD_MODNAME=\"${modname}\"")
    target_include_directories(${obj} PRIVATE ${LKPI_DIR}/include)
    if(L_DEFINES)
        target_compile_definitions(${obj} PRIVATE ${L_DEFINES})
    endif()
    target_compile_options(${obj} PRIVATE
        "SHELL:-idirafter ${LKPI_LINUX_SRC}/include/uapi"
        "SHELL:-idirafter ${LKPI_LINUX_SRC}/include"
        "SHELL:-idirafter ${CMAKE_SOURCE_DIR}/include")
    set(dll ${name}_idrv_dll)
    add_executable(${dll} $<TARGET_OBJECTS:${obj}> ${CMAKE_SOURCE_DIR}/modules/sdk/idrv_runtime.cpp)
    target_include_directories(${dll} PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/modules/sdk)
    target_compile_options(${dll} PRIVATE
        ${BASE_CXX_FLAGS} ${UEFI_CXX_FLAGS} ${SIZE_CXX_FLAGS}
        -mno-stack-arg-probe -DIDRV_BUILDING_MODULE=1)
    target_link_options(${dll} PRIVATE
        ${EFI_LINK_OPTIONS} ${SIZE_LINK_OPTIONS}
        -Wl,/dll -Wl,/noentry -Wl,/base:0x180000000)
    set_target_properties(${dll} PROPERTIES OUTPUT_NAME ${name} SUFFIX ".dll" LINKER_LANGUAGE CXX)
    if(L_TEST)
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
    if(NOT L_TEST)
        set(IDRV_INITRD_ENTRIES ${IDRV_INITRD_ENTRIES} System/Drivers/${name}.idrv:${out} PARENT_SCOPE)
        set(IDRV_INITRD_DEPENDS ${IDRV_INITRD_DEPENDS} ${out} PARENT_SCOPE)
    endif()
endfunction()

add_linux_module(linux-8139too
    LINUX drivers/net/ethernet/realtek/8139too.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-8139too/glue.c)
add_linux_module(linux-8139cp
    LINUX drivers/net/ethernet/realtek/8139cp.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-8139cp/glue.c)
add_linux_module(linux-genltest TEST NETLINK
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-genltest/genltest.c ${CMAKE_SOURCE_DIR}/modules/linux-genltest/glue.c)

# Linux's Wi-Fi stack (plans/linux-drivers.md step 3).
set(LKPI_CFG80211 core sysfs radiotap util reg scan nl80211 mlme ibss sme chan ethtool mesh ap trace ocb pmsr)
set(LKPI_WIRELESS_FILES)
foreach(f ${LKPI_CFG80211})
    list(APPEND LKPI_WIRELESS_FILES net/wireless/${f}.c)
endforeach()
set(LKPI_MAC80211 main status driver-ops sta_info wep aead_api wpa scan offchannel ht agg-tx agg-rx vht he
    s1g ibss iface link rate michael tkip aes_cmac aes_gmac fils_aead cfg ethtool rx spectmgmt tx key util parse
    wme chan trace mlme tdls ocb airtime eht wbrf pm rc80211_minstrel_ht)
foreach(f ${LKPI_MAC80211})
    list(APPEND LKPI_WIRELESS_FILES net/mac80211/${f}.c)
endforeach()
list(APPEND LKPI_WIRELESS_FILES drivers/net/wireless/virtual/mac80211_hwsim.c)
set(LKPI_WIRELESS_DEFINES CONFIG_MAC80211=1 CONFIG_MAC80211_MODULE=1 CONFIG_MAC80211_RC_MINSTREL=1
    CONFIG_MAC80211_RC_DEFAULT=\"minstrel_ht\" CONFIG_MAC80211_STA_HASH_MAX_SIZE=0
    CONFIG_MAC80211_HWSIM=1 CONFIG_MAC80211_HWSIM_MODULE=1
    CONFIG_CFG80211=1 CONFIG_CFG80211_MODULE=1 CONFIG_WIRELESS=1
    CONFIG_CFG80211_DEFAULT_PS=0 CONFIG_LIB80211=1
    LKPI_NO_INET=1)
add_linux_module(linux-wireless NETLINK WIRELESS
    LINUX ${LKPI_WIRELESS_FILES} lib/rbtree.c lib/rhashtable.c lib/math/gcd.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-wireless/glue.c
    DEFINES ${LKPI_WIRELESS_DEFINES})
