//========================================================================
// GLFW 3.4 Zandex - www.glfw.org
//------------------------------------------------------------------------
// Windows, events, the pointer lock, the clipboard and the screen for the
// Zandex platform (see zandex_platform.h).
//
// This software is provided 'as-is', without any express or implied
// warranty. (zlib license, as the rest of GLFW.)
//========================================================================

#include "internal.h"

#include <instantos/clipboard.h>

#include <stdlib.h>
#include <string.h>
#include <time.h>

/* KeyModifiers in the kernel's syscall.hpp. */
enum {
    ZX_MOD_SHIFT = 1 << 0,
    ZX_MOD_CONTROL = 1 << 1,
    ZX_MOD_ALT = 1 << 2,
    ZX_MOD_CAPS = 1 << 3,
    ZX_MOD_SUPER = 1 << 4,
    ZX_MOD_NUM = 1 << 5,
};

/* PointerEventAction. */
enum {
    ZX_POINTER_MOVE = 0,
    ZX_POINTER_BUTTON = 1,
    ZX_POINTER_SCROLL = 2,
};

enum { ZX_SYS_FB_INFO = 18 };

struct zx_fb_info {
    uint64_t addr;
    uint32_t width, height, pitch, pixel_format;
    uint64_t size;
    uint32_t red_mask, green_mask, blue_mask;
};

/* The modifiers of the last key event, for mouse buttons. */
static int lastMods;

static int glfwMods(unsigned zx)
{
    int mods = 0;
    if (zx & ZX_MOD_SHIFT)   mods |= GLFW_MOD_SHIFT;
    if (zx & ZX_MOD_CONTROL) mods |= GLFW_MOD_CONTROL;
    if (zx & ZX_MOD_ALT)     mods |= GLFW_MOD_ALT;
    if (zx & ZX_MOD_SUPER)   mods |= GLFW_MOD_SUPER;
    if (zx & ZX_MOD_CAPS)    mods |= GLFW_MOD_CAPS_LOCK;
    if (zx & ZX_MOD_NUM)     mods |= GLFW_MOD_NUM_LOCK;
    return mods;
}

static void screenSize(int* width, int* height)
{
    if (!_glfw.zandex.screenWidth)
    {
        struct zx_fb_info fb;
        memset(&fb, 0, sizeof(fb));
        _glfw.zandex.screenWidth = 1280;
        _glfw.zandex.screenHeight = 720;
        if (!instantos_failed(instantos_syscall(ZX_SYS_FB_INFO, (long) &fb, 0, 0, 0, 0)) &&
            fb.width && fb.height)
        {
            _glfw.zandex.screenWidth = (int) fb.width;
            _glfw.zandex.screenHeight = (int) fb.height;
        }
    }
    *width = _glfw.zandex.screenWidth;
    *height = _glfw.zandex.screenHeight;
}

//////////////////////////////////////////////////////////////////////////
//////                       The screen                             //////
//////////////////////////////////////////////////////////////////////////

static GLFWvidmode videoMode(void)
{
    GLFWvidmode mode;
    screenSize(&mode.width, &mode.height);
    mode.redBits = 8;
    mode.greenBits = 8;
    mode.blueBits = 8;
    mode.refreshRate = 60;
    return mode;
}

void _glfwPollMonitorsZandex(void)
{
    const GLFWvidmode mode = videoMode();
    // 96 dpi: the size only feeds content-scale guesses
    _GLFWmonitor* monitor = _glfwAllocMonitor("Zandex display",
                                              (int) (mode.width * 25.4f / 96.f),
                                              (int) (mode.height * 25.4f / 96.f));
    _glfwInputMonitor(monitor, GLFW_CONNECTED, _GLFW_INSERT_FIRST);
}

void _glfwGetMonitorWorkareaZandex(_GLFWmonitor* monitor, int* xpos, int* ypos, int* width, int* height)
{
    const GLFWvidmode mode = videoMode();
    // The taskbar floats 12 px above the bottom, 52 px high, 12 px clear of windows
    if (xpos)
        *xpos = 0;
    if (ypos)
        *ypos = 0;
    if (width)
        *width = mode.width;
    if (height)
        *height = mode.height > 76 ? mode.height - 76 : mode.height;
}

GLFWvidmode* _glfwGetVideoModesZandex(_GLFWmonitor* monitor, int* found)
{
    GLFWvidmode* mode = _glfw_calloc(1, sizeof(GLFWvidmode));
    *mode = videoMode();
    *found = 1;
    return mode;
}

GLFWbool _glfwGetVideoModeZandex(_GLFWmonitor* monitor, GLFWvidmode* mode)
{
    *mode = videoMode();
    return GLFW_TRUE;
}

//////////////////////////////////////////////////////////////////////////
//////                       Windows                                //////
//////////////////////////////////////////////////////////////////////////

static void requestFullscreen(_GLFWwindow* window, GLFWbool on)
{
    instantos_window_control(window->zandex.win.window,
                             on ? INSTANTOS_CONTROL_REQUEST_FULLSCREEN : INSTANTOS_CONTROL_REQUEST_WINDOWED);
}

GLFWbool _glfwCreateWindowZandex(_GLFWwindow* window,
                                 const _GLFWwndconfig* wndconfig,
                                 const _GLFWctxconfig* ctxconfig,
                                 const _GLFWfbconfig* fbconfig)
{
    int width = wndconfig->width, height = wndconfig->height;

    if (window->monitor)
        screenSize(&width, &height);
    if (instantos_window_create(&window->zandex.win, width, height,
                                window->title ? window->title : "GLFW") != 0)
    {
        _glfwInputError(GLFW_PLATFORM_ERROR, "Zandex: Failed to create a window");
        return GLFW_FALSE;
    }
    window->zandex.width = width;
    window->zandex.height = height;
    window->zandex.native.window = window->zandex.win.window;
    window->zandex.native.width = width;
    window->zandex.native.height = height;
    window->zandex.visible = GLFW_TRUE;

    if (ctxconfig->client != GLFW_NO_API)
    {
        if (ctxconfig->source == GLFW_NATIVE_CONTEXT_API ||
            ctxconfig->source == GLFW_EGL_CONTEXT_API)
        {
            if (!_glfwInitEGL())
                return GLFW_FALSE;
            if (!_glfwCreateContextEGL(window, ctxconfig, fbconfig))
                return GLFW_FALSE;
        }
        else
        {
            _glfwInputError(GLFW_API_UNAVAILABLE, "Zandex: OSMesa is not available");
            return GLFW_FALSE;
        }

        if (!_glfwRefreshContextAttribs(window, ctxconfig))
            return GLFW_FALSE;
    }

    if (window->monitor)
    {
        requestFullscreen(window, GLFW_TRUE);
        _glfwInputMonitorWindow(window->monitor, window);
    }
    // A new window gets the focus (and its FocusGained event follows)
    _glfw.zandex.focusedWindow = window;
    return GLFW_TRUE;
}

void _glfwDestroyWindowZandex(_GLFWwindow* window)
{
    if (window->monitor && window->monitor->window == window)
        _glfwInputMonitorWindow(window->monitor, NULL);
    if (_glfw.zandex.focusedWindow == window)
        _glfw.zandex.focusedWindow = NULL;
    if (window->context.destroy)
        window->context.destroy(window);
    if (window->zandex.win.window)
        instantos_window_destroy(&window->zandex.win);
    memset(&window->zandex.win, 0, sizeof(window->zandex.win));
}

void _glfwSetWindowTitleZandex(_GLFWwindow* window, const char* title)
{
    instantos_syscall(INSTANTOS_WSYS_WINDOW_SET_TITLE, (long) window->zandex.win.window, (long) title, 0, 0, 0);
}

void _glfwSetWindowIconZandex(_GLFWwindow* window, int count, const GLFWimage* images)
{
    // The taskbar takes an app's icon from its bundle
}

void _glfwSetWindowMonitorZandex(_GLFWwindow* window,
                                 _GLFWmonitor* monitor,
                                 int xpos, int ypos,
                                 int width, int height,
                                 int refreshRate)
{
    if (window->monitor == monitor)
        return;
    if (window->monitor && window->monitor->window == window)
        _glfwInputMonitorWindow(window->monitor, NULL);
    _glfwInputWindowMonitor(window, monitor);
    if (monitor)
        _glfwInputMonitorWindow(monitor, window);
    // The compositor answers with a Resized event
    requestFullscreen(window, monitor != NULL);
}

void _glfwGetWindowPosZandex(_GLFWwindow* window, int* xpos, int* ypos)
{
    if (xpos)
        *xpos = window->zandex.xpos;
    if (ypos)
        *ypos = window->zandex.ypos;
}

void _glfwSetWindowPosZandex(_GLFWwindow* window, int xpos, int ypos)
{
    // The compositor places windows
}

void _glfwGetWindowSizeZandex(_GLFWwindow* window, int* width, int* height)
{
    if (width)
        *width = window->zandex.width;
    if (height)
        *height = window->zandex.height;
}

void _glfwSetWindowSizeZandex(_GLFWwindow* window, int width, int height)
{
    // The user sizes windows (the frame's grip); fullscreen fills the screen
}

void _glfwSetWindowSizeLimitsZandex(_GLFWwindow* window,
                                    int minwidth, int minheight,
                                    int maxwidth, int maxheight)
{
}

void _glfwSetWindowAspectRatioZandex(_GLFWwindow* window, int n, int d)
{
}

void _glfwGetFramebufferSizeZandex(_GLFWwindow* window, int* width, int* height)
{
    _glfwGetWindowSizeZandex(window, width, height);
}

void _glfwGetWindowFrameSizeZandex(_GLFWwindow* window,
                                   int* left, int* top,
                                   int* right, int* bottom)
{
    const int framed = window->monitor == NULL;
    if (left)
        *left = framed ? INSTANTOS_FRAME_LEFT : 0;
    if (top)
        *top = framed ? INSTANTOS_FRAME_TOP : 0;
    if (right)
        *right = framed ? 1 : 0;
    if (bottom)
        *bottom = framed ? 1 : 0;
}

void _glfwGetWindowContentScaleZandex(_GLFWwindow* window, float* xscale, float* yscale)
{
    if (xscale)
        *xscale = 1.f;
    if (yscale)
        *yscale = 1.f;
}

void _glfwIconifyWindowZandex(_GLFWwindow* window)
{
    instantos_window_control(window->zandex.win.window, INSTANTOS_CONTROL_REQUEST_MINIMIZE);
    if (!window->zandex.iconified)
    {
        window->zandex.iconified = GLFW_TRUE;
        _glfwInputWindowIconify(window, GLFW_TRUE);
    }
}

void _glfwRestoreWindowZandex(_GLFWwindow* window)
{
    // Only the taskbar brings a minimized window back; it then gets the focus
}

void _glfwMaximizeWindowZandex(_GLFWwindow* window)
{
}

GLFWbool _glfwWindowMaximizedZandex(_GLFWwindow* window)
{
    return window->zandex.maximized;
}

GLFWbool _glfwWindowHoveredZandex(_GLFWwindow* window)
{
    return window->zandex.cursorX >= 0 && window->zandex.cursorY >= 0 &&
           window->zandex.cursorX < window->zandex.width && window->zandex.cursorY < window->zandex.height;
}

GLFWbool _glfwFramebufferTransparentZandex(_GLFWwindow* window)
{
    return GLFW_FALSE;
}

void _glfwSetWindowResizableZandex(_GLFWwindow* window, GLFWbool enabled)
{
}

void _glfwSetWindowDecoratedZandex(_GLFWwindow* window, GLFWbool enabled)
{
}

void _glfwSetWindowFloatingZandex(_GLFWwindow* window, GLFWbool enabled)
{
}

void _glfwSetWindowMousePassthroughZandex(_GLFWwindow* window, GLFWbool enabled)
{
}

float _glfwGetWindowOpacityZandex(_GLFWwindow* window)
{
    return 1.f;
}

void _glfwSetWindowOpacityZandex(_GLFWwindow* window, float opacity)
{
}

void _glfwSetRawMouseMotionZandex(_GLFWwindow *window, GLFWbool enabled)
{
    // A locked pointer's motion is the mouse's own already
}

GLFWbool _glfwRawMouseMotionSupportedZandex(void)
{
    return GLFW_TRUE;
}

void _glfwShowWindowZandex(_GLFWwindow* window)
{
    window->zandex.visible = GLFW_TRUE;
}

void _glfwRequestWindowAttentionZandex(_GLFWwindow* window)
{
}

void _glfwHideWindowZandex(_GLFWwindow* window)
{
    window->zandex.visible = GLFW_FALSE;
}

void _glfwFocusWindowZandex(_GLFWwindow* window)
{
    // The user gives the focus (a click, the taskbar)
}

GLFWbool _glfwWindowFocusedZandex(_GLFWwindow* window)
{
    return _glfw.zandex.focusedWindow == window;
}

GLFWbool _glfwWindowIconifiedZandex(_GLFWwindow* window)
{
    return window->zandex.iconified;
}

GLFWbool _glfwWindowVisibleZandex(_GLFWwindow* window)
{
    return window->zandex.visible;
}

//////////////////////////////////////////////////////////////////////////
//////                       Events                                 //////
//////////////////////////////////////////////////////////////////////////

// One UTF-8 character from the start of `s` (at most 8 bytes), 0 for none.
static uint32_t decodeUtf8(const char* s, int length)
{
    const unsigned char* u = (const unsigned char*) s;
    if (length < 1 || !u[0])
        return 0;
    if (u[0] < 0x80)
        return u[0];
    if ((u[0] & 0xE0) == 0xC0 && length >= 2)
        return ((u[0] & 0x1Fu) << 6) | (u[1] & 0x3Fu);
    if ((u[0] & 0xF0) == 0xE0 && length >= 3)
        return ((u[0] & 0x0Fu) << 12) | ((u[1] & 0x3Fu) << 6) | (u[2] & 0x3Fu);
    if ((u[0] & 0xF8) == 0xF0 && length >= 4)
        return ((u[0] & 0x07u) << 18) | ((u[1] & 0x3Fu) << 12) | ((u[2] & 0x3Fu) << 6) | (u[3] & 0x3Fu);
    return 0;
}

static void handleKey(_GLFWwindow* window, const struct instantos_event* e)
{
    const unsigned usage = e->key.keycode;
    const int mods = glfwMods(e->key.modifiers);
    const int key = usage <= GLFW_ZANDEX_SC_LAST ? _glfw.zandex.keycodes[usage] : GLFW_KEY_UNKNOWN;
    int action;

    lastMods = mods;
    if (e->key.action == INSTANTOS_KEY_RELEASE)
        action = GLFW_RELEASE;
    else if (e->key.action == INSTANTOS_KEY_REPEAT)
        action = GLFW_REPEAT;
    else
        action = GLFW_PRESS;

    _glfwInputKey(window, key < 0 ? GLFW_KEY_UNKNOWN : key, (int) usage, action, mods);

    if (action != GLFW_RELEASE && e->key.text[0])
    {
        const int plain = !(mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER));
        const uint32_t codepoint = decodeUtf8(e->key.text, (int) sizeof(e->key.text));
        if (codepoint >= 32 && codepoint != 127 && plain)
            _glfwInputChar(window, codepoint, mods, plain);
    }
}

static void handlePointer(_GLFWwindow* window, const struct instantos_event* e)
{
    if (window->cursorMode == GLFW_CURSOR_DISABLED)
    {
        // Locked: x, y stand still; the motion is the event's
        if (e->pointer.delta_x || e->pointer.delta_y)
        {
            _glfwInputCursorPos(window,
                                window->virtualCursorPosX + e->pointer.delta_x,
                                window->virtualCursorPosY + e->pointer.delta_y);
        }
    }
    else if (e->pointer.action != ZX_POINTER_SCROLL &&
             (e->pointer.x != window->zandex.cursorX || e->pointer.y != window->zandex.cursorY))
    {
        if (!window->zandex.entered)
        {
            window->zandex.entered = GLFW_TRUE;
            _glfwInputCursorEnter(window, GLFW_TRUE);
        }
        window->zandex.cursorX = e->pointer.x;
        window->zandex.cursorY = e->pointer.y;
        _glfwInputCursorPos(window, e->pointer.x, e->pointer.y);
    }

    if (e->pointer.action == ZX_POINTER_BUTTON)
    {
        static const int buttons[5] = { GLFW_MOUSE_BUTTON_LEFT, GLFW_MOUSE_BUTTON_RIGHT,
                                        GLFW_MOUSE_BUTTON_MIDDLE, GLFW_MOUSE_BUTTON_4,
                                        GLFW_MOUSE_BUTTON_5 };
        const unsigned now = e->pointer.buttons;
        const unsigned changed = now ^ window->zandex.buttons;
        int i;
        for (i = 0;  i < 5;  i++)
        {
            if (changed & (1u << i))
            {
                _glfwInputMouseClick(window, buttons[i],
                                     (now & (1u << i)) ? GLFW_PRESS : GLFW_RELEASE, lastMods);
            }
        }
        window->zandex.buttons = now;
    }
    else if (e->pointer.action == ZX_POINTER_SCROLL)
    {
        // Positive is away from the user, as GLFW's
        _glfwInputScroll(window, (double) e->pointer.delta_x, (double) e->pointer.delta_y);
    }
}

static void handleWindow(_GLFWwindow* window, const struct instantos_event* e)
{
    switch (e->window.action)
    {
        case INSTANTOS_WINDOW_FOCUS_GAINED:
            if (window->zandex.iconified)
            {
                window->zandex.iconified = GLFW_FALSE;
                _glfwInputWindowIconify(window, GLFW_FALSE);
            }
            _glfw.zandex.focusedWindow = window;
            _glfwInputWindowFocus(window, GLFW_TRUE);
            break;
        case INSTANTOS_WINDOW_FOCUS_LOST:
            if (_glfw.zandex.focusedWindow == window)
                _glfw.zandex.focusedWindow = NULL;
            window->zandex.buttons = 0;   // GLFW lets go of what was held
            _glfwInputWindowFocus(window, GLFW_FALSE);
            break;
        case INSTANTOS_WINDOW_CLOSE_REQUESTED:
            _glfwInputWindowCloseRequest(window);
            break;
        case INSTANTOS_WINDOW_RESIZED:
            if (e->window.width > 0 && e->window.height > 0)
            {
                const int moved = e->window.x + INSTANTOS_FRAME_LEFT != window->zandex.xpos ||
                                  e->window.y + INSTANTOS_FRAME_TOP != window->zandex.ypos;
                window->zandex.xpos = e->window.x + INSTANTOS_FRAME_LEFT;
                window->zandex.ypos = e->window.y + INSTANTOS_FRAME_TOP;
                if (moved)
                    _glfwInputWindowPos(window, window->zandex.xpos, window->zandex.ypos);
                if (e->window.width != window->zandex.width || e->window.height != window->zandex.height)
                {
                    // The next frame is drawn at this size
                    window->zandex.native.width = e->window.width;
                    window->zandex.native.height = e->window.height;
                    window->zandex.width = e->window.width;
                    window->zandex.height = e->window.height;
                    _glfwInputFramebufferSize(window, e->window.width, e->window.height);
                    _glfwInputWindowSize(window, e->window.width, e->window.height);
                }
                _glfwInputWindowDamage(window);
            }
            break;
        case INSTANTOS_WINDOW_MOVED:
            window->zandex.xpos = e->window.x + INSTANTOS_FRAME_LEFT;
            window->zandex.ypos = e->window.y + INSTANTOS_FRAME_TOP;
            _glfwInputWindowPos(window, window->zandex.xpos, window->zandex.ypos);
            break;
        default:
            break;
    }
}

// Every window's queued events; how many there were.
static int processEvents(void)
{
    int count = 0;
    _GLFWwindow* window = _glfw.windowListHead;

    while (window)
    {
        // The next one now: a close request's callback may destroy this one
        _GLFWwindow* next = window->next;
        struct instantos_event e;
        int budget = 256;

        while (window->zandex.win.window && budget-- > 0 &&
               instantos_window_next_event(&window->zandex.win, &e, 0))
        {
            count++;
            switch (e.type)
            {
                case INSTANTOS_EVENT_KEY:
                    handleKey(window, &e);
                    break;
                case INSTANTOS_EVENT_POINTER:
                    handlePointer(window, &e);
                    break;
                case INSTANTOS_EVENT_WINDOW:
                    handleWindow(window, &e);
                    break;
                default:
                    break;
            }
        }
        window = next;
    }
    return count;
}

void _glfwPollEventsZandex(void)
{
    processEvents();
}

static double nowSeconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

void _glfwWaitEventsTimeoutZandex(double timeout)
{
    const double end = nowSeconds() + timeout;
    const struct timespec step = { 0, 2000000 };   // 2 ms

    for (;;)
    {
        if (processEvents() > 0)
            return;
        if (__atomic_exchange_n(&_glfw.zandex.emptyEventPosted, 0, __ATOMIC_ACQ_REL))
            return;
        if (timeout >= 0 && nowSeconds() >= end)
            return;
        nanosleep(&step, NULL);
    }
}

void _glfwWaitEventsZandex(void)
{
    _glfwWaitEventsTimeoutZandex(-1.0);
}

void _glfwPostEmptyEventZandex(void)
{
    __atomic_store_n(&_glfw.zandex.emptyEventPosted, 1, __ATOMIC_RELEASE);
}

//////////////////////////////////////////////////////////////////////////
//////                       The pointer                            //////
//////////////////////////////////////////////////////////////////////////

void _glfwGetCursorPosZandex(_GLFWwindow* window, double* xpos, double* ypos)
{
    if (xpos)
        *xpos = window->zandex.cursorX;
    if (ypos)
        *ypos = window->zandex.cursorY;
}

void _glfwSetCursorPosZandex(_GLFWwindow* window, double x, double y)
{
    if (window->zandex.locked)
        return;
    // Only a focused window may move it; the Move event that follows matches
    if (instantos_window_warp_pointer(window->zandex.win.window, (int32_t) x, (int32_t) y) == 0)
    {
        window->zandex.cursorX = (int) x;
        window->zandex.cursorY = (int) y;
    }
}

void _glfwSetCursorModeZandex(_GLFWwindow* window, int mode)
{
    const int lock = mode == GLFW_CURSOR_DISABLED;
    if (lock == window->zandex.locked)
        return;
    // The compositor hides the pointer and sends only motion while the
    // window has the focus, and puts the pointer back where it was after
    instantos_window_control(window->zandex.win.window,
                             lock ? INSTANTOS_CONTROL_REQUEST_POINTER_LOCK
                                  : INSTANTOS_CONTROL_RELEASE_POINTER_LOCK);
    window->zandex.locked = lock;
}

GLFWbool _glfwCreateCursorZandex(_GLFWcursor* cursor,
                                 const GLFWimage* image,
                                 int xhot, int yhot)
{
    // The compositor draws one pointer for everyone
    return GLFW_TRUE;
}

GLFWbool _glfwCreateStandardCursorZandex(_GLFWcursor* cursor, int shape)
{
    return GLFW_TRUE;
}

void _glfwDestroyCursorZandex(_GLFWcursor* cursor)
{
}

void _glfwSetCursorZandex(_GLFWwindow* window, _GLFWcursor* cursor)
{
}

//////////////////////////////////////////////////////////////////////////
//////                       The clipboard                          //////
//////////////////////////////////////////////////////////////////////////

void _glfwSetClipboardStringZandex(const char* string)
{
    ic_set_text(string, strlen(string));
}

const char* _glfwGetClipboardStringZandex(void)
{
    int64_t size = ic_get(0, "text/plain", NULL, 0);
    char* text;

    if (size < 0)
    {
        _glfwInputError(GLFW_FORMAT_UNAVAILABLE, "Zandex: The clipboard holds no text");
        return NULL;
    }
    text = _glfw_calloc((size_t) size + 1, 1);
    if (!text)
        return NULL;
    if (size > 0 && ic_get(0, "text/plain", text, (uint64_t) size) < 0)
    {
        _glfw_free(text);
        return NULL;
    }
    _glfw_free(_glfw.zandex.clipboardString);
    _glfw.zandex.clipboardString = text;
    return text;
}

//////////////////////////////////////////////////////////////////////////
//////                       Keys                                   //////
//////////////////////////////////////////////////////////////////////////

const char* _glfwGetScancodeNameZandex(int scancode)
{
    // What the key types on the US layout (the only one so far)
    static const char* const names[0x39] = {
        [0x04] = "a", [0x05] = "b", [0x06] = "c", [0x07] = "d", [0x08] = "e", [0x09] = "f",
        [0x0A] = "g", [0x0B] = "h", [0x0C] = "i", [0x0D] = "j", [0x0E] = "k", [0x0F] = "l",
        [0x10] = "m", [0x11] = "n", [0x12] = "o", [0x13] = "p", [0x14] = "q", [0x15] = "r",
        [0x16] = "s", [0x17] = "t", [0x18] = "u", [0x19] = "v", [0x1A] = "w", [0x1B] = "x",
        [0x1C] = "y", [0x1D] = "z", [0x1E] = "1", [0x1F] = "2", [0x20] = "3", [0x21] = "4",
        [0x22] = "5", [0x23] = "6", [0x24] = "7", [0x25] = "8", [0x26] = "9", [0x27] = "0",
        [0x2D] = "-", [0x2E] = "=", [0x2F] = "[", [0x30] = "]", [0x31] = "\\", [0x32] = "\\",
        [0x33] = ";", [0x34] = "'", [0x35] = "`", [0x36] = ",", [0x37] = ".", [0x38] = "/",
    };
    static const char* const keypad[] = { "/", "*", "-", "+", NULL, "1", "2", "3", "4", "5",
                                           "6", "7", "8", "9", "0", "." };

    if (scancode < 0 || scancode > GLFW_ZANDEX_SC_LAST)
    {
        _glfwInputError(GLFW_INVALID_VALUE, "Invalid scancode %i", scancode);
        return NULL;
    }
    if (scancode < 0x39)
        return names[scancode];
    if (scancode >= 0x54 && scancode <= 0x63)
        return keypad[scancode - 0x54];
    if (scancode == 0x64)
        return "\\";
    if (scancode == 0x67)
        return "=";
    return NULL;
}

int _glfwGetKeyScancodeZandex(int key)
{
    return _glfw.zandex.scancodes[key];
}

void _glfwUpdatePreeditCursorRectangleZandex(_GLFWwindow* window)
{
}

void _glfwResetPreeditTextZandex(_GLFWwindow* window)
{
}

void _glfwSetIMEStatusZandex(_GLFWwindow* window, int active)
{
}

int _glfwGetIMEStatusZandex(_GLFWwindow* window)
{
    return GLFW_FALSE;
}

//////////////////////////////////////////////////////////////////////////
//////                       EGL and Vulkan                         //////
//////////////////////////////////////////////////////////////////////////

EGLenum _glfwGetEGLPlatformZandex(EGLint** attribs)
{
    // Mesa's default platform is InstantOS's, so eglGetDisplay's display is it
    return 0;
}

EGLNativeDisplayType _glfwGetEGLNativeDisplayZandex(void)
{
    return EGL_DEFAULT_DISPLAY;
}

EGLNativeWindowType _glfwGetEGLNativeWindowZandex(_GLFWwindow* window)
{
    return (EGLNativeWindowType) &window->zandex.native;
}

void _glfwGetRequiredInstanceExtensionsZandex(char** extensions)
{
    // VK_INSTANTOS_surface is not the loader's yet: no Vulkan windows
}

GLFWbool _glfwGetPhysicalDevicePresentationSupportZandex(VkInstance instance,
                                                         VkPhysicalDevice device,
                                                         uint32_t queuefamily)
{
    return GLFW_FALSE;
}

VkResult _glfwCreateWindowSurfaceZandex(VkInstance instance,
                                        _GLFWwindow* window,
                                        const VkAllocationCallbacks* allocator,
                                        VkSurfaceKHR* surface)
{
    _glfwInputError(GLFW_API_UNAVAILABLE, "Zandex: Vulkan windows are not available yet");
    return VK_ERROR_EXTENSION_NOT_PRESENT;
}
