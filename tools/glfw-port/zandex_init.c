//========================================================================
// GLFW 3.4 Zandex - www.glfw.org
//------------------------------------------------------------------------
// The Zandex platform's table and its key codes: a key event names the
// physical key by its USB HID usage, which is the scancode GLFW sees.
//
// This software is provided 'as-is', without any express or implied
// warranty. (zlib license, as the rest of GLFW.)
//========================================================================

#include "internal.h"

#include <stdlib.h>
#include <string.h>

GLFWbool _glfwConnectZandex(int platformID, _GLFWplatform* platform)
{
    const _GLFWplatform zandex =
    {
        .platformID = GLFW_PLATFORM_ZANDEX,
        .init = _glfwInitZandex,
        .terminate = _glfwTerminateZandex,
        .getCursorPos = _glfwGetCursorPosZandex,
        .setCursorPos = _glfwSetCursorPosZandex,
        .setCursorMode = _glfwSetCursorModeZandex,
        .setRawMouseMotion = _glfwSetRawMouseMotionZandex,
        .rawMouseMotionSupported = _glfwRawMouseMotionSupportedZandex,
        .createCursor = _glfwCreateCursorZandex,
        .createStandardCursor = _glfwCreateStandardCursorZandex,
        .destroyCursor = _glfwDestroyCursorZandex,
        .setCursor = _glfwSetCursorZandex,
        .getScancodeName = _glfwGetScancodeNameZandex,
        .getKeyScancode = _glfwGetKeyScancodeZandex,
        .setClipboardString = _glfwSetClipboardStringZandex,
        .getClipboardString = _glfwGetClipboardStringZandex,
        .updatePreeditCursorRectangle = _glfwUpdatePreeditCursorRectangleZandex,
        .resetPreeditText = _glfwResetPreeditTextZandex,
        .setIMEStatus = _glfwSetIMEStatusZandex,
        .getIMEStatus = _glfwGetIMEStatusZandex,
        .initJoysticks = _glfwInitJoysticksNull,
        .terminateJoysticks = _glfwTerminateJoysticksNull,
        .pollJoystick = _glfwPollJoystickNull,
        .getMappingName = _glfwGetMappingNameNull,
        .updateGamepadGUID = _glfwUpdateGamepadGUIDNull,
        .freeMonitor = _glfwFreeMonitorNull,
        .getMonitorPos = _glfwGetMonitorPosNull,
        .getMonitorContentScale = _glfwGetMonitorContentScaleNull,
        .getMonitorWorkarea = _glfwGetMonitorWorkareaZandex,
        .getVideoModes = _glfwGetVideoModesZandex,
        .getVideoMode = _glfwGetVideoModeZandex,
        .getGammaRamp = _glfwGetGammaRampNull,
        .setGammaRamp = _glfwSetGammaRampNull,
        .createWindow = _glfwCreateWindowZandex,
        .destroyWindow = _glfwDestroyWindowZandex,
        .setWindowTitle = _glfwSetWindowTitleZandex,
        .setWindowIcon = _glfwSetWindowIconZandex,
        .getWindowPos = _glfwGetWindowPosZandex,
        .setWindowPos = _glfwSetWindowPosZandex,
        .getWindowSize = _glfwGetWindowSizeZandex,
        .setWindowSize = _glfwSetWindowSizeZandex,
        .setWindowSizeLimits = _glfwSetWindowSizeLimitsZandex,
        .setWindowAspectRatio = _glfwSetWindowAspectRatioZandex,
        .getFramebufferSize = _glfwGetFramebufferSizeZandex,
        .getWindowFrameSize = _glfwGetWindowFrameSizeZandex,
        .getWindowContentScale = _glfwGetWindowContentScaleZandex,
        .iconifyWindow = _glfwIconifyWindowZandex,
        .restoreWindow = _glfwRestoreWindowZandex,
        .maximizeWindow = _glfwMaximizeWindowZandex,
        .showWindow = _glfwShowWindowZandex,
        .hideWindow = _glfwHideWindowZandex,
        .requestWindowAttention = _glfwRequestWindowAttentionZandex,
        .focusWindow = _glfwFocusWindowZandex,
        .setWindowMonitor = _glfwSetWindowMonitorZandex,
        .windowFocused = _glfwWindowFocusedZandex,
        .windowIconified = _glfwWindowIconifiedZandex,
        .windowVisible = _glfwWindowVisibleZandex,
        .windowMaximized = _glfwWindowMaximizedZandex,
        .windowHovered = _glfwWindowHoveredZandex,
        .framebufferTransparent = _glfwFramebufferTransparentZandex,
        .getWindowOpacity = _glfwGetWindowOpacityZandex,
        .setWindowResizable = _glfwSetWindowResizableZandex,
        .setWindowDecorated = _glfwSetWindowDecoratedZandex,
        .setWindowFloating = _glfwSetWindowFloatingZandex,
        .setWindowOpacity = _glfwSetWindowOpacityZandex,
        .setWindowMousePassthrough = _glfwSetWindowMousePassthroughZandex,
        .pollEvents = _glfwPollEventsZandex,
        .waitEvents = _glfwWaitEventsZandex,
        .waitEventsTimeout = _glfwWaitEventsTimeoutZandex,
        .postEmptyEvent = _glfwPostEmptyEventZandex,
        .getEGLPlatform = _glfwGetEGLPlatformZandex,
        .getEGLNativeDisplay = _glfwGetEGLNativeDisplayZandex,
        .getEGLNativeWindow = _glfwGetEGLNativeWindowZandex,
        .getRequiredInstanceExtensions = _glfwGetRequiredInstanceExtensionsZandex,
        .getPhysicalDevicePresentationSupport = _glfwGetPhysicalDevicePresentationSupportZandex,
        .createWindowSurface = _glfwCreateWindowSurfaceZandex
    };

    // Only where there is a compositor to talk to.
    long compositor = instantos_syscall(INSTANTOS_WSYS_SERVICE_CONNECT, (long) "graphics.compositor", 0, 0, 0, 0);
    if (instantos_failed(compositor) || compositor == 0)
    {
        if (platformID == GLFW_PLATFORM_ZANDEX)
            _glfwInputError(GLFW_PLATFORM_UNAVAILABLE, "Zandex: The compositor is not running");
        return GLFW_FALSE;
    }
    instantos_syscall(INSTANTOS_WSYS_CLOSE, compositor, 0, 0, 0, 0);

    *platform = zandex;
    return GLFW_TRUE;
}

static void mapKey(int usage, int key)
{
    _glfw.zandex.keycodes[usage] = (short) key;
    _glfw.zandex.scancodes[key] = (short) usage;
}

int _glfwInitZandex(void)
{
    int i;

    memset(_glfw.zandex.keycodes, -1, sizeof(_glfw.zandex.keycodes));
    memset(_glfw.zandex.scancodes, -1, sizeof(_glfw.zandex.scancodes));

    // USB HID usages (the keyboard page)
    for (i = 0;  i < 26;  i++)
        mapKey(0x04 + i, GLFW_KEY_A + i);
    for (i = 0;  i < 9;  i++)
        mapKey(0x1E + i, GLFW_KEY_1 + i);
    mapKey(0x27, GLFW_KEY_0);
    mapKey(0x28, GLFW_KEY_ENTER);
    mapKey(0x29, GLFW_KEY_ESCAPE);
    mapKey(0x2A, GLFW_KEY_BACKSPACE);
    mapKey(0x2B, GLFW_KEY_TAB);
    mapKey(0x2C, GLFW_KEY_SPACE);
    mapKey(0x2D, GLFW_KEY_MINUS);
    mapKey(0x2E, GLFW_KEY_EQUAL);
    mapKey(0x2F, GLFW_KEY_LEFT_BRACKET);
    mapKey(0x30, GLFW_KEY_RIGHT_BRACKET);
    mapKey(0x31, GLFW_KEY_BACKSLASH);
    mapKey(0x32, GLFW_KEY_WORLD_1);
    mapKey(0x33, GLFW_KEY_SEMICOLON);
    mapKey(0x34, GLFW_KEY_APOSTROPHE);
    mapKey(0x35, GLFW_KEY_GRAVE_ACCENT);
    mapKey(0x36, GLFW_KEY_COMMA);
    mapKey(0x37, GLFW_KEY_PERIOD);
    mapKey(0x38, GLFW_KEY_SLASH);
    mapKey(0x39, GLFW_KEY_CAPS_LOCK);
    for (i = 0;  i < 12;  i++)
        mapKey(0x3A + i, GLFW_KEY_F1 + i);
    mapKey(0x46, GLFW_KEY_PRINT_SCREEN);
    mapKey(0x47, GLFW_KEY_SCROLL_LOCK);
    mapKey(0x48, GLFW_KEY_PAUSE);
    mapKey(0x49, GLFW_KEY_INSERT);
    mapKey(0x4A, GLFW_KEY_HOME);
    mapKey(0x4B, GLFW_KEY_PAGE_UP);
    mapKey(0x4C, GLFW_KEY_DELETE);
    mapKey(0x4D, GLFW_KEY_END);
    mapKey(0x4E, GLFW_KEY_PAGE_DOWN);
    mapKey(0x4F, GLFW_KEY_RIGHT);
    mapKey(0x50, GLFW_KEY_LEFT);
    mapKey(0x51, GLFW_KEY_DOWN);
    mapKey(0x52, GLFW_KEY_UP);
    mapKey(0x53, GLFW_KEY_NUM_LOCK);
    mapKey(0x54, GLFW_KEY_KP_DIVIDE);
    mapKey(0x55, GLFW_KEY_KP_MULTIPLY);
    mapKey(0x56, GLFW_KEY_KP_SUBTRACT);
    mapKey(0x57, GLFW_KEY_KP_ADD);
    mapKey(0x58, GLFW_KEY_KP_ENTER);
    for (i = 0;  i < 9;  i++)
        mapKey(0x59 + i, GLFW_KEY_KP_1 + i);
    mapKey(0x62, GLFW_KEY_KP_0);
    mapKey(0x63, GLFW_KEY_KP_DECIMAL);
    mapKey(0x64, GLFW_KEY_WORLD_2);
    mapKey(0x65, GLFW_KEY_MENU);
    mapKey(0x67, GLFW_KEY_KP_EQUAL);
    for (i = 0;  i < 12;  i++)
        mapKey(0x68 + i, GLFW_KEY_F13 + i);
    mapKey(0xE0, GLFW_KEY_LEFT_CONTROL);
    mapKey(0xE1, GLFW_KEY_LEFT_SHIFT);
    mapKey(0xE2, GLFW_KEY_LEFT_ALT);
    mapKey(0xE3, GLFW_KEY_LEFT_SUPER);
    mapKey(0xE4, GLFW_KEY_RIGHT_CONTROL);
    mapKey(0xE5, GLFW_KEY_RIGHT_SHIFT);
    mapKey(0xE6, GLFW_KEY_RIGHT_ALT);
    mapKey(0xE7, GLFW_KEY_RIGHT_SUPER);

    _glfwPollMonitorsZandex();
    return GLFW_TRUE;
}

void _glfwTerminateZandex(void)
{
    free(_glfw.zandex.clipboardString);
    _glfwTerminateEGL();
    memset(&_glfw.zandex, 0, sizeof(_glfw.zandex));
}
