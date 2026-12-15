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
    cmake_parse_arguments(L "TEST;NETLINK;WIRELESS;PHYLIB;USB;CRYPTO" "" "LINUX;LIBRARY;SOURCES;DEFINES;INCLUDES" ${ARGN})
    set(linux_files)
    set(extra_sources)
    if(L_NETLINK)
        list(APPEND L_LINUX lib/nlattr.c)
        file(GLOB extra_sources CONFIGURE_DEPENDS ${LKPI_DIR}/src/netlink/*.c)
    endif()
    # PHYLIB: Linux's PHY core and MDIO bus (drivers/net/phy) and the generic
    # PHY drivers; a module adds the PHY drivers its hardware needs.
    if(L_PHYLIB)
        list(APPEND L_LINUX
            drivers/net/phy/phy_device.c drivers/net/phy/phy.c drivers/net/phy/phy-core.c
            drivers/net/phy/phy-c45.c drivers/net/phy/mdio_bus.c drivers/net/phy/mdio_device.c
            drivers/net/phy/linkmode.c drivers/net/phy/mdio-boardinfo.c)
        file(GLOB phy_sources CONFIGURE_DEPENDS ${LKPI_DIR}/src/phy/*.c)
        list(APPEND L_DEFINES CONFIG_PHYLIB=1 CONFIG_MDIO_DEVICE=1)
        list(APPEND extra_sources ${phy_sources})
    endif()
    # USB: the layer's USB core (src/usb) under Linux's usb.h; the glue is
    # LKPI_IDRV_USB_MODULE.
    if(L_USB)
        file(GLOB usb_sources CONFIGURE_DEPENDS ${LKPI_DIR}/src/usb/*.c)
        list(APPEND extra_sources ${usb_sources})
        list(APPEND L_DEFINES CONFIG_USB=1 CONFIG_USB_USBNET=1)
    endif()
    if(L_WIRELESS)
        list(APPEND L_LINUX lib/crypto/aes.c lib/crypto/utils.c lib/crypto/arc4.c)
        file(GLOB wireless_sources CONFIGURE_DEPENDS ${LKPI_DIR}/src/wireless/*.c)
        list(APPEND extra_sources ${wireless_sources})
    elseif(L_CRYPTO)
        # CRYPTO: the transforms alone (src/wireless/crypto.c: AES modes, sha256)
        list(APPEND L_LINUX lib/crypto/aes.c lib/crypto/utils.c)
        list(APPEND extra_sources ${LKPI_DIR}/src/wireless/crypto.c)
    endif()
    foreach(f ${L_LINUX})
        if(NOT EXISTS ${LKPI_LINUX_SRC}/${f})
            message(STATUS "Linux driver module ${name}: ${LKPI_LINUX_SRC}/${f} missing "
                           "(tools/linux-port/fetch-linux.sh), skipped")
            return()
        endif()
        list(APPEND linux_files ${LKPI_LINUX_SRC}/${f})
    endforeach()
    # LIBRARY: Linux files that are modules of their own there (8390.c, the
    # PHY drivers), built with LKPI_LIBRARY_FILE so their module_init does not
    # take the module's: it becomes lkpi_libinit_<file> (broadcom.c:
    # lkpi_libinit_broadcom), which the glue runs among its INITCALLS when the
    # library registers something (a PHY driver). A file is LIBRARY in every
    # module that has it (the definition belongs to the source file).
    foreach(f ${L_LIBRARY})
        if(NOT EXISTS ${LKPI_LINUX_SRC}/${f})
            message(STATUS "Linux driver module ${name}: ${LKPI_LINUX_SRC}/${f} missing, skipped")
            return()
        endif()
        list(APPEND linux_files ${LKPI_LINUX_SRC}/${f})
        get_filename_component(lib ${f} NAME_WE)
        string(REPLACE "-" "_" lib ${lib})
        set_source_files_properties(${LKPI_LINUX_SRC}/${f} PROPERTIES
            COMPILE_DEFINITIONS "LKPI_LIBRARY_FILE=1;LKPI_LIBRARY_INIT=lkpi_libinit_${lib}")
    endforeach()
    set(obj ${name}_lkpi_obj)
    add_library(${obj} OBJECT ${LKPI_SOURCES} ${extra_sources} ${linux_files} ${L_SOURCES})
    string(REPLACE "linux-" "" modname ${name})
    target_compile_options(${obj} PRIVATE ${LKPI_C_FLAGS} "-DKBUILD_MODNAME=\"${modname}\"")
    target_include_directories(${obj} PRIVATE ${LKPI_DIR}/include)
    # INCLUDES: a driver's own directories, as its Makefile's ccflags -I (atlantic)
    foreach(d ${L_INCLUDES})
        target_include_directories(${obj} PRIVATE ${LKPI_LINUX_SRC}/${d})
    endforeach()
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
# Linux's drivers for PC NICs Zandex has no driver of its own for
# (plans/linux-ethernet.md step 4): Broadcom NetXtreme/NetLink (tg3, with
# phylib for the chips that use it) and Qualcomm Atheros (alx, atl1c).
add_linux_module(linux-tg3 PHYLIB
    LINUX drivers/net/ethernet/broadcom/tg3.c drivers/net/phy/bcm-phy-lib.c
    LIBRARY drivers/net/phy/broadcom.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-tg3/glue.c)
add_linux_module(linux-alx
    LINUX drivers/net/ethernet/atheros/alx/main.c drivers/net/ethernet/atheros/alx/hw.c
          drivers/net/ethernet/atheros/alx/ethtool.c
    LIBRARY drivers/net/mdio.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-alx/glue.c)
add_linux_module(linux-atl1c
    LINUX drivers/net/ethernet/atheros/atl1c/atl1c_main.c drivers/net/ethernet/atheros/atl1c/atl1c_hw.c
          drivers/net/ethernet/atheros/atl1c/atl1c_ethtool.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-atl1c/glue.c)
# 10G and older gigabit NICs (plans/linux-ethernet.md step 7): Intel's 10G
# (ixgbe; DCB, FCoE, IPsec offload, debugfs and hwmon left out as in a kernel
# configured without them), Aquantia AQtion (atlantic, without MACsec and PTP),
# Marvell Yukon-2 (sky2) and Broadcom NetXtreme II (bnx2, firmware in bnx2/).
add_linux_module(linux-ixgbe NETLINK PHYLIB
    LINUX drivers/net/ethernet/intel/ixgbe/ixgbe_main.c drivers/net/ethernet/intel/ixgbe/ixgbe_common.c
          drivers/net/ethernet/intel/ixgbe/ixgbe_ethtool.c drivers/net/ethernet/intel/ixgbe/ixgbe_82599.c
          drivers/net/ethernet/intel/ixgbe/ixgbe_82598.c drivers/net/ethernet/intel/ixgbe/ixgbe_phy.c
          drivers/net/ethernet/intel/ixgbe/ixgbe_sriov.c drivers/net/ethernet/intel/ixgbe/ixgbe_mbx.c
          drivers/net/ethernet/intel/ixgbe/ixgbe_x540.c drivers/net/ethernet/intel/ixgbe/ixgbe_x550.c
          drivers/net/ethernet/intel/ixgbe/ixgbe_lib.c drivers/net/ethernet/intel/ixgbe/ixgbe_ptp.c
          drivers/net/ethernet/intel/ixgbe/ixgbe_xsk.c kernel/time/timecounter.c
    LIBRARY drivers/net/mdio.c drivers/net/phy/mdio_devres.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-ixgbe/glue.c)
set(LKPI_ATLANTIC aq_main aq_nic aq_pci_func aq_vec aq_ring aq_hw_utils aq_ethtool aq_drvinfo aq_filters aq_phy
    hw_atl/hw_atl_a0 hw_atl/hw_atl_b0 hw_atl/hw_atl_utils hw_atl/hw_atl_utils_fw2x hw_atl/hw_atl_llh
    hw_atl2/hw_atl2 hw_atl2/hw_atl2_utils hw_atl2/hw_atl2_utils_fw hw_atl2/hw_atl2_llh macsec/macsec_api)
set(LKPI_ATLANTIC_FILES)
foreach(f ${LKPI_ATLANTIC})
    list(APPEND LKPI_ATLANTIC_FILES drivers/net/ethernet/aquantia/atlantic/${f}.c)
endforeach()
add_linux_module(linux-atlantic
    LINUX ${LKPI_ATLANTIC_FILES}
    INCLUDES drivers/net/ethernet/aquantia/atlantic
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-atlantic/glue.c)
add_linux_module(linux-sky2
    LINUX drivers/net/ethernet/marvell/sky2.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-sky2/glue.c)
add_linux_module(linux-bnx2
    LINUX drivers/net/ethernet/broadcom/bnx2.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-bnx2/glue.c)

# Linux's wired drivers QEMU emulates, as tests of the layer (plans/linux-ethernet.md
# step 1); the native e1000 keeps 8254x devices on the system image.
add_linux_module(linux-e1000 TEST
    LINUX drivers/net/ethernet/intel/e1000/e1000_main.c drivers/net/ethernet/intel/e1000/e1000_hw.c
          drivers/net/ethernet/intel/e1000/e1000_ethtool.c drivers/net/ethernet/intel/e1000/e1000_param.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-e1000/glue.c)
add_linux_module(linux-e100 TEST
    LINUX drivers/net/ethernet/intel/e100.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-e100/glue.c)
add_linux_module(linux-tulip TEST
    LINUX drivers/net/ethernet/dec/tulip/tulip_core.c drivers/net/ethernet/dec/tulip/eeprom.c
          drivers/net/ethernet/dec/tulip/interrupt.c drivers/net/ethernet/dec/tulip/media.c
          drivers/net/ethernet/dec/tulip/timer.c drivers/net/ethernet/dec/tulip/21142.c
          drivers/net/ethernet/dec/tulip/pnic.c drivers/net/ethernet/dec/tulip/pnic2.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-tulip/glue.c)
add_linux_module(linux-ne2k-pci TEST
    LINUX drivers/net/ethernet/8390/ne2k-pci.c
    LIBRARY drivers/net/ethernet/8390/8390.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-ne2k-pci/glue.c)
add_linux_module(linux-phytest TEST PHYLIB
    LINUX drivers/net/phy/bcm-phy-lib.c
    LIBRARY drivers/net/phy/broadcom.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-phytest/glue.c)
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

# Linux's CDC Ethernet (ECM) driver on usbnet over the layer's USB core: QEMU's
# usb-net in place of the kernel's built-in CDC-ECM driver (step 5's check).
add_linux_module(linux-cdc-ether TEST USB
    LIBRARY drivers/net/usb/usbnet.c drivers/net/usb/cdc_ether.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-cdc-ether/glue.c)

# USB Ethernet adapters (plans/linux-ethernet.md step 6): Realtek RTL8152/8153/
# 8156 (r8152, with rtl_nic firmware; its selector switches RTL8153s out of
# CDC-ECM), ASIX AX88179/178A, CDC-NCM, and the older ASIX AX88772/178 (with
# phylink and the ASIX PHY). A CDC-ECM device none of them takes still goes to
# the kernel's built-in driver.
add_linux_module(linux-r8152 USB PHYLIB CRYPTO
    LINUX drivers/net/usb/r8152.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-r8152/glue.c)
add_linux_module(linux-ax88179 USB
    LINUX drivers/net/usb/ax88179_178a.c
    LIBRARY drivers/net/usb/usbnet.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-ax88179/glue.c)
add_linux_module(linux-cdc-ncm USB
    LINUX drivers/net/usb/cdc_ncm.c
    LIBRARY drivers/net/usb/usbnet.c drivers/net/usb/cdc_ether.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-cdc-ncm/glue.c)
add_linux_module(linux-asix USB PHYLIB
    LINUX drivers/net/usb/asix_devices.c drivers/net/usb/asix_common.c drivers/net/usb/ax88172a.c
    LIBRARY drivers/net/usb/usbnet.c drivers/net/phy/ax88796b.c drivers/net/phy/phylink.c
            drivers/net/phy/swphy.c
    SOURCES ${CMAKE_SOURCE_DIR}/modules/linux-asix/glue.c)
