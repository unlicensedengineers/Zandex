# vcpkg triplet of the Ladybird port (tools/ladybird-port): InstantOS is Linux
# for the ports, built by the mlibc compiler wrappers. Release only, shared
# libraries, as Ladybird's own Linux triplet.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)
set(VCPKG_CMAKE_SYSTEM_NAME Linux)
set(VCPKG_BUILD_TYPE release)
set(VCPKG_MESON_NATIVE_FILE "${CMAKE_CURRENT_LIST_DIR}/../native-meson.ini")
# GNU libiconv: mlibc has none (the port takes glibc's for granted on Linux).
set(X_VCPKG_BUILD_GNU_LIBICONV 1)
set(VCPKG_MAKE_BUILD_TRIPLET "--host=x86_64-unknown-linux-musl")
set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/../toolchain.cmake")
