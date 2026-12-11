//========================================================================
// GLFW 3.4 Zandex - www.glfw.org
//------------------------------------------------------------------------
// The Zandex platform: each GLFW window is a compositor window
// (<instantos/window.h>), OpenGL and OpenGL ES go through Mesa's EGL on its
// InstantOS platform (the EGL native window is the compositor window, so each
// frame is a GPU buffer the compositor shows), and GLFW_CURSOR_DISABLED is
// the compositor's pointer lock. Monitors, gamma and joysticks are the Null
// platform's (always built in). Copied into GLFW's src/ by
// tools/build-lwjgl-deps.sh (tools/glfw-port/patch-glfw.py wires it in).
//
// This software is provided 'as-is', without any express or implied
// warranty. (zlib license, as the rest of GLFW.)
//========================================================================

#include <instantos/window.h>

#define GLFW_ZANDEX_WINDOW_STATE          _GLFWwindowZandex zandex;
#define GLFW_ZANDEX_LIBRARY_WINDOW_STATE  _GLFWlibraryZandex zandex;

// The highest USB HID usage a key event carries (the keyboard page).
#define GLFW_ZANDEX_SC_LAST 0xE7

typedef struct _GLFWwindowZandex
{
    struct instantos_window       win;
    struct instantos_egl_window   native;   // EGL's native window: its size is the next frame's
    int                           xpos, ypos;   // the content's, on the screen
    int                           width, height;
    unsigned                      buttons;      // pointer buttons held (bit 0 left, 1 right, 2 middle)
    int                           visible;
    int                           iconified;
    int                           maximized;
    int                           locked;       // the pointer lock asked for
    int                           entered;      // the pointer has been over it
    double                        cursorX, cursorY; // where the pointer was last seen, in the content
} _GLFWwindowZandex;

typedef struct _GLFWlibraryZandex
{
    _GLFWwindow*    focusedWindow;
    short int       keycodes[GLFW_ZANDEX_SC_LAST + 1];   // HID usage -> GLFW key
    short int       scancodes[GLFW_KEY_LAST + 1];        // GLFW key -> HID usage
    char*           clipboardString;
    volatile int    emptyEventPosted;
    int             screenWidth, screenHeight;
} _GLFWlibraryZandex;

GLFWbool _glfwConnectZandex(int platformID, _GLFWplatform* platform);
int _glfwInitZandex(void);
void _glfwTerminateZandex(void);

void _glfwPollMonitorsZandex(void);
void _glfwGetMonitorWorkareaZandex(_GLFWmonitor* monitor, int* xpos, int* ypos, int* width, int* height);
GLFWvidmode* _glfwGetVideoModesZandex(_GLFWmonitor* monitor, int* found);
GLFWbool _glfwGetVideoModeZandex(_GLFWmonitor* monitor, GLFWvidmode* mode);

GLFWbool _glfwCreateWindowZandex(_GLFWwindow* window, const _GLFWwndconfig* wndconfig, const _GLFWctxconfig* ctxconfig, const _GLFWfbconfig* fbconfig);
void _glfwDestroyWindowZandex(_GLFWwindow* window);
void _glfwSetWindowTitleZandex(_GLFWwindow* window, const char* title);
void _glfwSetWindowIconZandex(_GLFWwindow* window, int count, const GLFWimage* images);
void _glfwSetWindowMonitorZandex(_GLFWwindow* window, _GLFWmonitor* monitor, int xpos, int ypos, int width, int height, int refreshRate);
void _glfwGetWindowPosZandex(_GLFWwindow* window, int* xpos, int* ypos);
void _glfwSetWindowPosZandex(_GLFWwindow* window, int xpos, int ypos);
void _glfwGetWindowSizeZandex(_GLFWwindow* window, int* width, int* height);
void _glfwSetWindowSizeZandex(_GLFWwindow* window, int width, int height);
void _glfwSetWindowSizeLimitsZandex(_GLFWwindow* window, int minwidth, int minheight, int maxwidth, int maxheight);
void _glfwSetWindowAspectRatioZandex(_GLFWwindow* window, int n, int d);
void _glfwGetFramebufferSizeZandex(_GLFWwindow* window, int* width, int* height);
void _glfwGetWindowFrameSizeZandex(_GLFWwindow* window, int* left, int* top, int* right, int* bottom);
void _glfwGetWindowContentScaleZandex(_GLFWwindow* window, float* xscale, float* yscale);
void _glfwIconifyWindowZandex(_GLFWwindow* window);
void _glfwRestoreWindowZandex(_GLFWwindow* window);
void _glfwMaximizeWindowZandex(_GLFWwindow* window);
GLFWbool _glfwWindowMaximizedZandex(_GLFWwindow* window);
GLFWbool _glfwWindowHoveredZandex(_GLFWwindow* window);
GLFWbool _glfwFramebufferTransparentZandex(_GLFWwindow* window);
void _glfwSetWindowResizableZandex(_GLFWwindow* window, GLFWbool enabled);
void _glfwSetWindowDecoratedZandex(_GLFWwindow* window, GLFWbool enabled);
void _glfwSetWindowFloatingZandex(_GLFWwindow* window, GLFWbool enabled);
void _glfwSetWindowMousePassthroughZandex(_GLFWwindow* window, GLFWbool enabled);
float _glfwGetWindowOpacityZandex(_GLFWwindow* window);
void _glfwSetWindowOpacityZandex(_GLFWwindow* window, float opacity);
void _glfwSetRawMouseMotionZandex(_GLFWwindow *window, GLFWbool enabled);
GLFWbool _glfwRawMouseMotionSupportedZandex(void);
void _glfwShowWindowZandex(_GLFWwindow* window);
void _glfwRequestWindowAttentionZandex(_GLFWwindow* window);
void _glfwHideWindowZandex(_GLFWwindow* window);
void _glfwFocusWindowZandex(_GLFWwindow* window);
GLFWbool _glfwWindowFocusedZandex(_GLFWwindow* window);
GLFWbool _glfwWindowIconifiedZandex(_GLFWwindow* window);
GLFWbool _glfwWindowVisibleZandex(_GLFWwindow* window);
void _glfwPollEventsZandex(void);
void _glfwWaitEventsZandex(void);
void _glfwWaitEventsTimeoutZandex(double timeout);
void _glfwPostEmptyEventZandex(void);
void _glfwGetCursorPosZandex(_GLFWwindow* window, double* xpos, double* ypos);
void _glfwSetCursorPosZandex(_GLFWwindow* window, double x, double y);
void _glfwSetCursorModeZandex(_GLFWwindow* window, int mode);
GLFWbool _glfwCreateCursorZandex(_GLFWcursor* cursor, const GLFWimage* image, int xhot, int yhot);
GLFWbool _glfwCreateStandardCursorZandex(_GLFWcursor* cursor, int shape);
void _glfwDestroyCursorZandex(_GLFWcursor* cursor);
void _glfwSetCursorZandex(_GLFWwindow* window, _GLFWcursor* cursor);
void _glfwSetClipboardStringZandex(const char* string);
const char* _glfwGetClipboardStringZandex(void);
const char* _glfwGetScancodeNameZandex(int scancode);
int _glfwGetKeyScancodeZandex(int key);

void _glfwUpdatePreeditCursorRectangleZandex(_GLFWwindow* window);
void _glfwResetPreeditTextZandex(_GLFWwindow* window);
void _glfwSetIMEStatusZandex(_GLFWwindow* window, int active);
int _glfwGetIMEStatusZandex(_GLFWwindow* window);

EGLenum _glfwGetEGLPlatformZandex(EGLint** attribs);
EGLNativeDisplayType _glfwGetEGLNativeDisplayZandex(void);
EGLNativeWindowType _glfwGetEGLNativeWindowZandex(_GLFWwindow* window);

void _glfwGetRequiredInstanceExtensionsZandex(char** extensions);
GLFWbool _glfwGetPhysicalDevicePresentationSupportZandex(VkInstance instance, VkPhysicalDevice device, uint32_t queuefamily);
VkResult _glfwCreateWindowSurfaceZandex(VkInstance instance, _GLFWwindow* window, const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface);
