/*
 * SDL3 video driver for Zandex: each SDL window is a compositor window
 * (<instantos/window.h>), drawn through a shared-memory surface (the window
 * framebuffer, so SDL's software renderer and SDL_GetWindowSurface work).
 * Key events carry USB HID usages, which are SDL's scancodes; text comes with
 * the key. OpenGL and OpenGL ES go through Mesa's EGL on its InstantOS
 * platform: a GL window's EGL surface is the compositor window itself (struct
 * instantos_egl_window), so each frame is a GPU buffer the compositor shows.
 * Relative mouse mode is the compositor's pointer lock: the pointer hidden and
 * parked, every motion a delta (LWJGL 3.4.3 / Minecraft 26.3+'s camera).
 *
 * Copied into SDL's src/video/zandex by tools/build-sdl3.sh.
 */
#include "SDL_internal.h"

#if defined(__INSTANTOS__)

#include "../SDL_sysvideo.h"
#include "../SDL_pixels_c.h"
#include "../../events/SDL_events_c.h"
#include "../../events/SDL_keyboard_c.h"
#include "../../events/SDL_mouse_c.h"
#include "../../events/SDL_windowevents_c.h"

#include <instantos/window.h>
#include <instantos/clipboard.h>
#include <time.h>
#include <unistd.h>

#ifdef SDL_VIDEO_OPENGL_EGL
#include "../SDL_egl_c.h"
#endif

enum {
    ZX_SYS_FB_INFO = 18,
    ZX_SYS_SHARED_MAP = 45,
    ZX_SYS_SHARED_FREE = 46,
    ZX_SYS_SURFACE_CREATE = 47,
    ZX_FORMAT_BGRA8 = 1,
};

/* KeyModifiers in syscall.hpp. */
enum {
    ZX_MOD_SHIFT = 1 << 0,
    ZX_MOD_CONTROL = 1 << 1,
    ZX_MOD_ALT = 1 << 2,
    ZX_MOD_CAPS = 1 << 3,
    ZX_MOD_SUPER = 1 << 4,
    ZX_MOD_NUM = 1 << 5,
};

/* Pointer actions. */
enum {
    ZX_POINTER_MOVE = 0,
    ZX_POINTER_BUTTON = 1,
    ZX_POINTER_SCROLL = 2,
};

struct fb_info {
    uint64_t addr;
    uint32_t width, height, pitch, pixel_format;
    uint64_t size;
    uint32_t red_mask, green_mask, blue_mask;
};

struct SDL_WindowData {
    struct instantos_window win;
    long surface;          /* the framebuffer's surface */
    long shown;            /* the surface the window shows */
    Uint32 *pixels;
    int width, height;
    Uint16 buttons;        /* pointer buttons held */
    bool locked;           /* the compositor's pointer lock asked for */
#ifdef SDL_VIDEO_OPENGL_EGL
    struct instantos_egl_window native; /* EGL's native window: its size is the next frame's */
    EGLSurface egl_surface;
#endif
};

/* For SDL_zandexvulkan.c: the compositor window a Vulkan surface goes on. */
uint64_t ZX_WindowHandle(SDL_Window *window)
{
    return window->internal ? window->internal->win.window : 0;
}

#ifdef SDL_VIDEO_VULKAN
bool ZX_Vulkan_LoadLibrary(SDL_VideoDevice *_this, const char *path);
void ZX_Vulkan_UnloadLibrary(SDL_VideoDevice *_this);
char const * const *ZX_Vulkan_GetInstanceExtensions(SDL_VideoDevice *_this, Uint32 *count);
bool ZX_Vulkan_CreateSurface(SDL_VideoDevice *_this, SDL_Window *window, VkInstance instance,
                             const struct VkAllocationCallbacks *allocator, VkSurfaceKHR *surface);
void ZX_Vulkan_DestroySurface(SDL_VideoDevice *_this, VkInstance instance, VkSurfaceKHR surface,
                              const struct VkAllocationCallbacks *allocator);
#endif

static SDL_AtomicInt zx_wakeup;
static bool zx_skip_restore_warp;

static void ZX_FreeSurface(long surface)
{
    if (surface) {
        instantos_syscall(ZX_SYS_SHARED_FREE, surface, 0, 0, 0, 0);
    }
}

/* ---- Framebuffer ---- */

static bool ZX_CreateWindowFramebuffer(SDL_VideoDevice *_this, SDL_Window *window, SDL_PixelFormat *format,
                                       void **pixels, int *pitch)
{
    SDL_WindowData *data = window->internal;
    int w, h;
    long surface, mapped;

    SDL_GetWindowSizeInPixels(window, &w, &h);
    if (w <= 0 || h <= 0) {
        return SDL_SetError("zandex: empty window");
    }
    surface = instantos_syscall(ZX_SYS_SURFACE_CREATE, w, h, ZX_FORMAT_BGRA8, 0, 0);
    if (instantos_failed(surface)) {
        return SDL_SetError("zandex: surface_create failed");
    }
    mapped = instantos_syscall(ZX_SYS_SHARED_MAP, surface, 0, 0, 0, 0);
    if (instantos_failed(mapped) || mapped == 0) {
        ZX_FreeSurface(surface);
        return SDL_SetError("zandex: shared_map failed");
    }
    /* The old one stays on screen until the new one has a frame. */
    if (data->surface && data->surface != data->shown) {
        ZX_FreeSurface(data->surface);
    }
    data->surface = surface;
    data->pixels = (Uint32 *)mapped;
    data->width = w;
    data->height = h;
    *format = SDL_PIXELFORMAT_XRGB8888; /* B, G, R, X in memory */
    *pixels = data->pixels;
    *pitch = w * 4;
    return true;
}

static bool ZX_UpdateWindowFramebuffer(SDL_VideoDevice *_this, SDL_Window *window, const SDL_Rect *rects,
                                       int numrects)
{
    SDL_WindowData *data = window->internal;
    SDL_Rect all;
    int i, x, y;

    if (!data || !data->pixels) {
        return SDL_SetError("zandex: no framebuffer");
    }
    if (data->shown != data->surface) {
        /* A new surface goes up whole. */
        all.x = all.y = 0;
        all.w = data->width;
        all.h = data->height;
        rects = &all;
        numrects = 1;
    }
    for (i = 0; i < numrects; ++i) {
        SDL_Rect r = rects[i];
        if (r.x < 0) { r.w += r.x; r.x = 0; }
        if (r.y < 0) { r.h += r.y; r.y = 0; }
        if (r.x + r.w > data->width) r.w = data->width - r.x;
        if (r.y + r.h > data->height) r.h = data->height - r.y;
        if (r.w <= 0 || r.h <= 0) continue;
        /* The window shows alpha; SDL leaves X as it likes. */
        for (y = r.y; y < r.y + r.h; ++y) {
            Uint32 *row = data->pixels + (size_t)y * data->width + r.x;
            for (x = 0; x < r.w; ++x) row[x] |= 0xFF000000u;
        }
        if (data->shown != data->surface) {
            if (instantos_failed(instantos_syscall(INSTANTOS_WSYS_WINDOW_ATTACH_SURFACE,
                                                   (long)data->win.window, data->surface, 0, 0, 0))) {
                return SDL_SetError("zandex: window_attach_surface failed");
            }
            ZX_FreeSurface(data->shown);
            data->shown = data->surface;
        }
        instantos_syscall(INSTANTOS_WSYS_SURFACE_COMMIT, data->surface, r.x, r.y,
                          ((long)r.w << 32) | (long)r.h, 0);
    }
    return true;
}

static void ZX_DestroyWindowFramebuffer(SDL_VideoDevice *_this, SDL_Window *window)
{
    /* Kept until the next one is made or the window goes: the window must
     * keep showing something while SDL resizes. */
}

/* ---- Windows ---- */

static void ZX_ApplyLock(SDL_WindowData *data, bool lock)
{
    if (data->locked == lock) return;
    instantos_window_control(data->win.window, lock ? INSTANTOS_CONTROL_REQUEST_POINTER_LOCK
                                                    : INSTANTOS_CONTROL_RELEASE_POINTER_LOCK);
    data->locked = lock;
}

static bool ZX_CreateWindow(SDL_VideoDevice *_this, SDL_Window *window, SDL_PropertiesID create_props)
{
    SDL_WindowData *data = (SDL_WindowData *)SDL_calloc(1, sizeof(SDL_WindowData));
    if (!data) {
        return false;
    }
    if (instantos_window_create(&data->win, window->w, window->h,
                                window->title ? window->title : "SDL") != 0) {
        SDL_free(data);
        return SDL_SetError("zandex: could not make a window (is the compositor running?)");
    }
    window->internal = data;
#ifdef SDL_VIDEO_OPENGL_EGL
    if (window->flags & SDL_WINDOW_OPENGL) {
        if (!_this->egl_data && !SDL_GL_LoadLibrary(NULL)) {
            instantos_window_destroy(&data->win);
            SDL_free(data);
            window->internal = NULL;
            return false;
        }
        data->native.window = data->win.window;
        data->native.width = window->w;
        data->native.height = window->h;
        data->egl_surface = SDL_EGL_CreateSurface(_this, window, (NativeWindowType)(uintptr_t)&data->native);
        if (data->egl_surface == EGL_NO_SURFACE) {
            instantos_window_destroy(&data->win);
            SDL_free(data);
            window->internal = NULL;
            return false; /* SDL_EGL_CreateSurface said why */
        }
    }
#endif
    if (window->flags & SDL_WINDOW_FULLSCREEN) {
        instantos_window_control(data->win.window, INSTANTOS_CONTROL_REQUEST_FULLSCREEN);
    }
    /* Relative mode may be on already (the app turned it on before). */
    if (SDL_GetMouse()->relative_mode) {
        ZX_ApplyLock(data, true);
    }
    /* A new window has the focus. */
    SDL_SetMouseFocus(window);
    SDL_SetKeyboardFocus(window);
    return true;
}

static void ZX_DestroyWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
    SDL_WindowData *data = window->internal;
    if (!data) return;
#ifdef SDL_VIDEO_OPENGL_EGL
    if (data->egl_surface != EGL_NO_SURFACE && _this->egl_data) {
        /* No MakeCurrent(NULL) here: SDL_DestroyWindow already lets go of a
         * context current on this window, and one current on another window
         * must stay (Minecraft 26.x destroys a test window while its context
         * is current on a hidden one). */
        SDL_EGL_DestroySurface(_this, data->egl_surface);
        data->egl_surface = EGL_NO_SURFACE;
    }
#endif
    instantos_window_destroy(&data->win);
    if (data->surface != data->shown) ZX_FreeSurface(data->surface);
    ZX_FreeSurface(data->shown);
    SDL_free(data);
    window->internal = NULL;
}

static void ZX_SetWindowTitle(SDL_VideoDevice *_this, SDL_Window *window)
{
    SDL_WindowData *data = window->internal;
    if (data && window->title) {
        instantos_syscall(INSTANTOS_WSYS_WINDOW_SET_TITLE, (long)data->win.window, (long)window->title, 0, 0, 0);
    }
}

static SDL_FullscreenResult ZX_SetWindowFullscreen(SDL_VideoDevice *_this, SDL_Window *window,
                                                   SDL_VideoDisplay *display, SDL_FullscreenOp fullscreen)
{
    SDL_WindowData *data = window->internal;
    if (!data) return SDL_FULLSCREEN_FAILED;
    instantos_window_control(data->win.window, fullscreen ? INSTANTOS_CONTROL_REQUEST_FULLSCREEN
                                                          : INSTANTOS_CONTROL_REQUEST_WINDOWED);
    /* The compositor's Resized event that follows gives the size. */
    return SDL_FULLSCREEN_SUCCEEDED;
}

static void ZX_MinimizeWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
    SDL_WindowData *data = window->internal;
    if (data) {
        instantos_window_control(data->win.window, INSTANTOS_CONTROL_REQUEST_MINIMIZE);
    }
}

/* ---- The mouse ---- */

static bool ZX_SetRelativeMouseMode(bool enabled)
{
    /* The lock holds only while a window has the focus, so every window asks;
     * the compositor applies it to the focused one. */
    SDL_VideoDevice *video = SDL_GetVideoDevice();
    SDL_Window *window;
    if (!video) return SDL_SetError("zandex: no video");
    for (window = video->windows; window; window = window->next) {
        if (window->internal) ZX_ApplyLock(window->internal, enabled);
    }
    /* SDL warps to its own idea of the pointer next (clamped to the window
     * while relative); the compositor has already put it back where it was
     * locked, and its next Move event tells SDL where. */
    zx_skip_restore_warp = !enabled;
    return true;
}

static bool ZX_WarpMouse(SDL_Window *window, float x, float y)
{
    SDL_WindowData *data = window ? window->internal : NULL;
    if (zx_skip_restore_warp) {
        zx_skip_restore_warp = false;
        return true;
    }
    if (!data) return SDL_SetError("zandex: no window");
    if (data->locked) return true; /* the compositor parks it */
    /* Only the focused window may move it; the Move event that follows matches. */
    if (instantos_window_warp_pointer(data->win.window, (int32_t)x, (int32_t)y) != 0) {
        return SDL_SetError("zandex: the window does not have the focus");
    }
    SDL_SendMouseMotion(0, window, SDL_GLOBAL_MOUSE_ID, false, x, y);
    return true;
}

static SDL_Cursor *ZX_CreateCursor(SDL_Surface *surface, int hot_x, int hot_y)
{
    /* The compositor draws one pointer for everyone. */
    return (SDL_Cursor *)SDL_calloc(1, sizeof(SDL_Cursor));
}

static SDL_Cursor *ZX_CreateSystemCursor(SDL_SystemCursor id)
{
    return (SDL_Cursor *)SDL_calloc(1, sizeof(SDL_Cursor));
}

static bool ZX_ShowCursor(SDL_Cursor *cursor)
{
    return true;
}

static void ZX_FreeCursor(SDL_Cursor *cursor)
{
    SDL_free(cursor);
}

/* ---- Events ---- */

static void ZX_HandleKey(SDL_Window *window, const struct instantos_event *e)
{
    const Uint16 mods = e->key.modifiers;
    const SDL_Scancode code = (SDL_Scancode)e->key.keycode; /* HID usage = scancode */
    const bool valid = code > SDL_SCANCODE_UNKNOWN && code < SDL_SCANCODE_COUNT;
    char text[9];

    SDL_ToggleModState(SDL_KMOD_CAPS, (mods & ZX_MOD_CAPS) != 0);
    SDL_ToggleModState(SDL_KMOD_NUM, (mods & ZX_MOD_NUM) != 0);
    if (SDL_GetKeyboardFocus() != window) {
        SDL_SetKeyboardFocus(window);
    }
    if (e->key.action == INSTANTOS_KEY_RELEASE) {
        if (valid) SDL_SendKeyboardKey(0, SDL_GLOBAL_KEYBOARD_ID, e->key.keycode, code, false);
        return;
    }
    if (valid) {
        SDL_SendKeyboardKey(0, SDL_GLOBAL_KEYBOARD_ID, e->key.keycode, code, true); /* a held key: a repeat */
    }
    if (e->key.text[0] && (unsigned char)e->key.text[0] >= 32 && e->key.text[0] != 127 &&
        !(mods & (ZX_MOD_CONTROL | ZX_MOD_ALT | ZX_MOD_SUPER))) {
        SDL_memcpy(text, e->key.text, 8);
        text[8] = 0;
        SDL_SendKeyboardText(text); /* only while text input is on */
    }
}

static Uint8 ZX_SDLButton(Uint16 bit)
{
    switch (bit) {
    case 1: return SDL_BUTTON_LEFT;
    case 2: return SDL_BUTTON_RIGHT;
    case 4: return SDL_BUTTON_MIDDLE;
    case 8: return SDL_BUTTON_X1;
    default: return SDL_BUTTON_X2;
    }
}

static void ZX_HandlePointer(SDL_Window *window, SDL_WindowData *data, const struct instantos_event *e)
{
    if (SDL_GetMouseFocus() != window) {
        SDL_SetMouseFocus(window);
    }
    if (e->pointer.action != ZX_POINTER_SCROLL) {
        if (data->locked) {
            /* Locked: x, y stand still; the motion is the event's. */
            if (e->pointer.delta_x || e->pointer.delta_y) {
                SDL_SendMouseMotion(0, window, SDL_GLOBAL_MOUSE_ID, true, (float)e->pointer.delta_x,
                                    (float)e->pointer.delta_y);
            }
        } else {
            SDL_SendMouseMotion(0, window, SDL_GLOBAL_MOUSE_ID, false, (float)e->pointer.x, (float)e->pointer.y);
        }
    }
    switch (e->pointer.action) {
    case ZX_POINTER_BUTTON: {
        const Uint16 now = e->pointer.buttons;
        const Uint16 changed = now ^ data->buttons;
        Uint16 bit;
        for (bit = 1; bit <= 16; bit <<= 1) {
            if (changed & bit) {
                SDL_SendMouseButton(0, window, SDL_GLOBAL_MOUSE_ID, ZX_SDLButton(bit), (now & bit) != 0);
            }
        }
        data->buttons = now;
        break;
    }
    case ZX_POINTER_SCROLL:
        /* Positive is away from the user, as SDL's. */
        SDL_SendMouseWheel(0, window, SDL_GLOBAL_MOUSE_ID, (float)e->pointer.delta_x, (float)e->pointer.delta_y,
                           SDL_MOUSEWHEEL_NORMAL);
        break;
    default:
        break;
    }
}

static void ZX_HandleWindow(SDL_Window *window, SDL_WindowData *data, const struct instantos_event *e)
{
    switch (e->window.action) {
    case INSTANTOS_WINDOW_FOCUS_GAINED:
        SDL_SetKeyboardFocus(window);
        break;
    case INSTANTOS_WINDOW_FOCUS_LOST:
        if (SDL_GetKeyboardFocus() == window) SDL_SetKeyboardFocus(NULL);
        if (data->buttons) {
            Uint16 bit;
            for (bit = 1; bit <= 16; bit <<= 1) {
                if (data->buttons & bit) SDL_SendMouseButton(0, window, SDL_GLOBAL_MOUSE_ID, ZX_SDLButton(bit), false);
            }
            data->buttons = 0;
        }
        break;
    case INSTANTOS_WINDOW_CLOSE_REQUESTED:
        SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_CLOSE_REQUESTED, 0, 0);
        break;
    case INSTANTOS_WINDOW_RESIZED:
        if (e->window.width > 0 && e->window.height > 0) {
#ifdef SDL_VIDEO_OPENGL_EGL
            data->native.width = e->window.width; /* the next frame is drawn at this size */
            data->native.height = e->window.height;
#endif
            SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_MOVED, e->window.x + INSTANTOS_FRAME_LEFT,
                                e->window.y + INSTANTOS_FRAME_TOP);
            SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_RESIZED, e->window.width, e->window.height);
        }
        break;
    case INSTANTOS_WINDOW_MOVED:
        SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_MOVED, e->window.x + INSTANTOS_FRAME_LEFT,
                            e->window.y + INSTANTOS_FRAME_TOP);
        break;
    default:
        break;
    }
}

static int ZX_ProcessEvents(SDL_VideoDevice *_this)
{
    SDL_Window *window, *next;
    int count = 0;
    for (window = _this->windows; window; window = next) {
        struct instantos_event e;
        int budget = 256;
        next = window->next;
        while (budget-- > 0 && window->internal && instantos_window_next_event(&window->internal->win, &e, 0)) {
            SDL_WindowData *data = window->internal;
            count++;
            switch (e.type) {
            case INSTANTOS_EVENT_KEY: ZX_HandleKey(window, &e); break;
            case INSTANTOS_EVENT_POINTER: ZX_HandlePointer(window, data, &e); break;
            case INSTANTOS_EVENT_WINDOW: ZX_HandleWindow(window, data, &e); break;
            default: break;
            }
        }
    }
    return count;
}

static void ZX_PumpEvents(SDL_VideoDevice *_this)
{
    zx_skip_restore_warp = false;
    ZX_ProcessEvents(_this);
}

/* 1 when events came or a wakeup was sent, 0 on timeout (timeoutNS < 0: none). */
static int ZX_WaitEventTimeout(SDL_VideoDevice *_this, Sint64 timeoutNS)
{
    const Uint64 end = timeoutNS >= 0 ? SDL_GetTicksNS() + (Uint64)timeoutNS : 0;
    const struct timespec step = { 0, 2000000 }; /* 2 ms */
    for (;;) {
        if (ZX_ProcessEvents(_this) > 0) return 1;
        if (SDL_SetAtomicInt(&zx_wakeup, 0)) return 1;
        if (timeoutNS >= 0 && SDL_GetTicksNS() >= end) return 0;
        nanosleep(&step, NULL);
    }
}

static void ZX_SendWakeupEvent(SDL_VideoDevice *_this, SDL_Window *window)
{
    SDL_SetAtomicInt(&zx_wakeup, 1);
}

/* ---- The clipboard ---- */

static bool ZX_SetClipboardText(SDL_VideoDevice *_this, const char *text)
{
    return ic_set_text(text, SDL_strlen(text)) >= 0 ? true : SDL_SetError("zandex: clipboard refused");
}

static char *ZX_GetClipboardText(SDL_VideoDevice *_this)
{
    int64_t size = ic_get(0, "text/plain", NULL, 0);
    char *text;
    if (size < 0) return SDL_strdup("");
    text = (char *)SDL_malloc((size_t)size + 1);
    if (!text) return NULL;
    size = size > 0 ? ic_get(0, "text/plain", text, (uint64_t)size) : 0;
    text[size > 0 ? size : 0] = 0;
    return text;
}

static bool ZX_HasClipboardText(SDL_VideoDevice *_this)
{
    return ic_get(0, "text/plain", NULL, 0) > 0;
}

/* ---- OpenGL ---- */

#ifdef SDL_VIDEO_OPENGL_EGL
static bool ZX_GL_LoadLibrary(SDL_VideoDevice *_this, const char *path)
{
    /* Mesa's default platform is InstantOS's, so the default display is it. */
    return SDL_EGL_LoadLibrary(_this, path, (NativeDisplayType)EGL_DEFAULT_DISPLAY, 0);
}

static SDL_GLContext ZX_GL_CreateContext(SDL_VideoDevice *_this, SDL_Window *window)
{
    SDL_WindowData *data = window->internal;
    return SDL_EGL_CreateContext(_this, data ? data->egl_surface : EGL_NO_SURFACE);
}

static bool ZX_GL_MakeCurrent(SDL_VideoDevice *_this, SDL_Window *window, SDL_GLContext context)
{
    SDL_WindowData *data = window ? window->internal : NULL;
    return SDL_EGL_MakeCurrent(_this, data ? data->egl_surface : EGL_NO_SURFACE, context);
}

static bool ZX_GL_SwapWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
    return SDL_EGL_SwapBuffers(_this, window->internal->egl_surface);
}

static SDL_EGLSurface ZX_GL_GetEGLSurface(SDL_VideoDevice *_this, SDL_Window *window)
{
    return window->internal ? window->internal->egl_surface : EGL_NO_SURFACE;
}
#endif

/* ---- Device ---- */

static bool ZX_VideoInit(SDL_VideoDevice *_this)
{
    SDL_DisplayMode mode;
    struct fb_info fb;
    SDL_Mouse *mouse = SDL_GetMouse();

    SDL_zero(mode);
    SDL_zero(fb);
    mode.format = SDL_PIXELFORMAT_XRGB8888;
    mode.w = 1280;
    mode.h = 720;
    mode.refresh_rate = 60.0f;
    if (!instantos_failed(instantos_syscall(ZX_SYS_FB_INFO, (long)&fb, 0, 0, 0, 0)) && fb.width && fb.height) {
        mode.w = (int)fb.width;
        mode.h = (int)fb.height;
    }
    if (SDL_AddBasicVideoDisplay(&mode) == 0) {
        return false;
    }

    mouse->CreateCursor = ZX_CreateCursor;
    mouse->CreateSystemCursor = ZX_CreateSystemCursor;
    mouse->ShowCursor = ZX_ShowCursor;
    mouse->FreeCursor = ZX_FreeCursor;
    mouse->WarpMouse = ZX_WarpMouse;
    mouse->SetRelativeMouseMode = ZX_SetRelativeMouseMode;
    SDL_SetDefaultCursor(ZX_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT));

    /* SDL_GetWindowSurface draws into the window's shared memory, never
     * through a GL texture; and without the GPU (softpipe draws a few frames
     * a second) SDL_CreateRenderer picks the software renderer unless the
     * program or the user names another (SDL_RENDER_DRIVER=opengles2). */
    SDL_SetHintWithPriority(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0", SDL_HINT_DEFAULT);
    if (access("/dev/dri/renderD128", F_OK) != 0) {
        SDL_SetHintWithPriority(SDL_HINT_RENDER_DRIVER, "software", SDL_HINT_DEFAULT);
    }
    return true;
}

static bool ZX_SetDisplayMode(SDL_VideoDevice *_this, SDL_VideoDisplay *display, SDL_DisplayMode *mode)
{
    return true;
}

static void ZX_VideoQuit(SDL_VideoDevice *_this)
{
}

static void ZX_DeleteDevice(SDL_VideoDevice *device)
{
    SDL_free(device);
}

static SDL_VideoDevice *ZX_CreateDevice(void)
{
    SDL_VideoDevice *device = (SDL_VideoDevice *)SDL_calloc(1, sizeof(SDL_VideoDevice));
    if (!device) {
        return NULL;
    }
    device->VideoInit = ZX_VideoInit;
    device->VideoQuit = ZX_VideoQuit;
    device->SetDisplayMode = ZX_SetDisplayMode;
    device->PumpEvents = ZX_PumpEvents;
    device->WaitEventTimeout = ZX_WaitEventTimeout;
    device->SendWakeupEvent = ZX_SendWakeupEvent;
    device->CreateSDLWindow = ZX_CreateWindow;
    device->DestroyWindow = ZX_DestroyWindow;
    device->SetWindowTitle = ZX_SetWindowTitle;
    device->SetWindowFullscreen = ZX_SetWindowFullscreen;
    device->MinimizeWindow = ZX_MinimizeWindow;
    device->CreateWindowFramebuffer = ZX_CreateWindowFramebuffer;
    device->UpdateWindowFramebuffer = ZX_UpdateWindowFramebuffer;
    device->DestroyWindowFramebuffer = ZX_DestroyWindowFramebuffer;
    device->SetClipboardText = ZX_SetClipboardText;
    device->GetClipboardText = ZX_GetClipboardText;
    device->HasClipboardText = ZX_HasClipboardText;
#ifdef SDL_VIDEO_OPENGL_EGL
    device->GL_LoadLibrary = ZX_GL_LoadLibrary;
    device->GL_GetProcAddress = SDL_EGL_GetProcAddressInternal;
    device->GL_UnloadLibrary = SDL_EGL_UnloadLibrary;
    device->GL_CreateContext = ZX_GL_CreateContext;
    device->GL_MakeCurrent = ZX_GL_MakeCurrent;
    device->GL_GetEGLSurface = ZX_GL_GetEGLSurface;
    device->GL_SetSwapInterval = SDL_EGL_SetSwapInterval;
    device->GL_GetSwapInterval = SDL_EGL_GetSwapInterval;
    device->GL_SwapWindow = ZX_GL_SwapWindow;
    device->GL_DestroyContext = SDL_EGL_DestroyContext;
#endif
#ifdef SDL_VIDEO_VULKAN
    device->Vulkan_LoadLibrary = ZX_Vulkan_LoadLibrary;
    device->Vulkan_UnloadLibrary = ZX_Vulkan_UnloadLibrary;
    device->Vulkan_GetInstanceExtensions = ZX_Vulkan_GetInstanceExtensions;
    device->Vulkan_CreateSurface = ZX_Vulkan_CreateSurface;
    device->Vulkan_DestroySurface = ZX_Vulkan_DestroySurface;
#endif
    device->free = ZX_DeleteDevice;
    return device;
}

VideoBootStrap ZANDEX_bootstrap = {
    "zandex", "Zandex compositor windows",
    ZX_CreateDevice,
    NULL, /* no ShowMessageBox */
    false
};

#endif /* __INSTANTOS__ */
