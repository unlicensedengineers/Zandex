// libGL.so.1 for LWJGL on Zandex (tools/build-lwjgl.sh). Zandex's Mesa has no
// GLX: desktop OpenGL contexts are EGL's (GLFW and SDL make them through the
// InstantOS EGL platform). LWJGL's GL.create() opens libGL.so.1 and looks every
// function up through glXGetProcAddress, so this library answers that with
// eglGetProcAddress, which in Mesa returns core functions too
// (EGL_KHR_get_all_proc_addresses). It ships with LWJGL's natives only.
#include <EGL/egl.h>

typedef void (*GLXextFuncPtr)(void);

__attribute__((visibility("default"))) GLXextFuncPtr glXGetProcAddress(const unsigned char* name) {
    return (GLXextFuncPtr)eglGetProcAddress((const char*)name);
}

__attribute__((visibility("default"))) GLXextFuncPtr glXGetProcAddressARB(const unsigned char* name) {
    return (GLXextFuncPtr)eglGetProcAddress((const char*)name);
}
