# The InstantOS front end (copied to UI/InstantOS by build-ladybird.sh). The
# window is drawn by the desktop's UI library, whose sources are built here
# against mlibc and libc++; its headers, with the standard ones it stands in
# for replaced, are in INSTANTOS_UI_INCLUDE (make-ui-include.sh).
add_library(instantos_ui STATIC
    Chrome.cpp
    ${INSTANTOS_ILIBCXX}/src/ui/app.cpp
    ${INSTANTOS_ILIBCXX}/src/ui/canvas.cpp
    ${INSTANTOS_ILIBCXX}/src/ui/clipboard.cpp
    ${INSTANTOS_ILIBCXX}/src/ui/controls.cpp
    ${INSTANTOS_ILIBCXX}/src/ui/dialogs.cpp
    ${INSTANTOS_ILIBCXX}/src/ui/font.cpp
    ${INSTANTOS_ILIBCXX}/src/ui/image.cpp
    ${INSTANTOS_ILIBCXX}/src/ui/theme.cpp
    ${INSTANTOS_ILIBCXX}/src/ui/window.cpp
    ${INSTANTOS_ILIBCXX}/src/svg_renderer.cpp
    ${INSTANTOS_ILIBCXX}/src/syscall.cpp
)
target_include_directories(instantos_ui SYSTEM BEFORE PRIVATE ${INSTANTOS_UI_INCLUDE})
target_compile_definitions(instantos_ui PRIVATE INSTANTOS_MLIBC)
target_compile_options(instantos_ui PRIVATE -w -fno-rtti -fno-exceptions)

add_executable(ladybird main.cpp)
target_include_directories(ladybird PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${LADYBIRD_SOURCE_DIR} ${LADYBIRD_SOURCE_DIR}/Services)
target_link_libraries(ladybird PRIVATE instantos_ui AK LibCore LibCompositing LibFileSystem LibGfx LibHTTP LibIPC LibMain LibRequests LibThreading LibURL LibWebCommon LibWebView)
target_compile_options(ladybird PRIVATE -Wno-missing-field-initializers)
