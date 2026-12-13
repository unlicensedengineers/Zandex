// Copyright (C) 2026 Unlicensed Engineers. SPDX-License-Identifier: GPL-2.0-only
//
// Windows of the zandex platform plugin: a compositor window per top-level
// QWindow (made when shown, gone when hidden), a popup window for menus,
// drop-down lists and tooltips (placed by us in screen coordinates, never
// focused), the backing store's picture copied into a shared-memory surface,
// and the window's event queue read when its fd is readable.

#include "qzandex.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QPointer>
#include <QtGui/QCursor>
#include <QtGui/QGuiApplication>
#include <QtGui/QWindow>
#include <qpa/qwindowsysteminterface.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

QT_BEGIN_NAMESPACE

namespace {

// ZANDEX_QPA_DEBUG=1: every flush, expose and visibility change on stderr.
bool debugOn()
{
    static const bool on = std::getenv("ZANDEX_QPA_DEBUG") != nullptr;
    return on;
}
#define ZDEBUG(...) do { if (debugOn()) { std::fprintf(stderr, "[zandex] " __VA_ARGS__); std::fputc('\n', stderr); } } while (0)

enum {
    ZX_SYS_SHARED_MAP = 45,
    ZX_SYS_SHARED_FREE = 46,
    ZX_SYS_SURFACE_CREATE = 47,
    ZX_FORMAT_BGRA8 = 1,
};

// KeyModifiers in syscall.hpp.
enum {
    ZX_MOD_SHIFT = 1 << 0,
    ZX_MOD_CONTROL = 1 << 1,
    ZX_MOD_ALT = 1 << 2,
    ZX_MOD_SUPER = 1 << 4,
};

enum {
    ZX_POINTER_MOVE = 0,
    ZX_POINTER_BUTTON = 1,
    ZX_POINTER_SCROLL = 2,
};

ulong timestamp()
{
    static QElapsedTimer timer;
    if (!timer.isValid())
        timer.start();
    return ulong(timer.elapsed());
}

// The window the pointer was last over (for Enter and Leave).
QPointer<QWindow> g_under;

Qt::MouseButton qtButton(uint16_t bit)
{
    switch (bit) {
    case 1: return Qt::LeftButton;
    case 2: return Qt::RightButton;
    case 4: return Qt::MiddleButton;
    case 8: return Qt::BackButton;
    default: return Qt::ForwardButton;
    }
}

Qt::MouseButtons qtButtons(uint16_t bits)
{
    Qt::MouseButtons b;
    for (uint16_t bit = 1; bit <= 16; bit <<= 1) {
        if (bits & bit)
            b |= qtButton(bit);
    }
    return b;
}

Qt::KeyboardModifiers qtModifiers(uint16_t mods)
{
    Qt::KeyboardModifiers m;
    if (mods & ZX_MOD_SHIFT) m |= Qt::ShiftModifier;
    if (mods & ZX_MOD_CONTROL) m |= Qt::ControlModifier;
    if (mods & ZX_MOD_ALT) m |= Qt::AltModifier;
    if (mods & ZX_MOD_SUPER) m |= Qt::MetaModifier;
    return m;
}

bool isPopupType(const QWindow *window)
{
    switch (window->type()) {
    case Qt::Popup:
    case Qt::ToolTip:
    case Qt::Drawer:
        return true;
    default:
        return false;
    }
}

void freeSurface(long surface)
{
    if (surface)
        instantos_syscall(ZX_SYS_SHARED_FREE, surface, 0, 0, 0, 0);
}

} // namespace

// ---- Keys ----

int qZandexKey(uint16_t usage, const char *text, bool *keypad)
{
    *keypad = false;
    if (usage >= 0x04 && usage <= 0x1d)
        return Qt::Key_A + (usage - 0x04);
    if (usage >= 0x1e && usage <= 0x26)
        return Qt::Key_1 + (usage - 0x1e);
    if (usage == 0x27)
        return Qt::Key_0;
    if (usage >= 0x3a && usage <= 0x45)
        return Qt::Key_F1 + (usage - 0x3a);
    if (usage >= 0x68 && usage <= 0x73)
        return Qt::Key_F13 + (usage - 0x68);
    switch (usage) {
    case 0x28: return Qt::Key_Return;
    case 0x29: return Qt::Key_Escape;
    case 0x2a: return Qt::Key_Backspace;
    case 0x2b: return Qt::Key_Tab;
    case 0x2c: return Qt::Key_Space;
    case 0x39: return Qt::Key_CapsLock;
    case 0x46: return Qt::Key_Print;
    case 0x47: return Qt::Key_ScrollLock;
    case 0x48: return Qt::Key_Pause;
    case 0x49: return Qt::Key_Insert;
    case 0x4a: return Qt::Key_Home;
    case 0x4b: return Qt::Key_PageUp;
    case 0x4c: return Qt::Key_Delete;
    case 0x4d: return Qt::Key_End;
    case 0x4e: return Qt::Key_PageDown;
    case 0x4f: return Qt::Key_Right;
    case 0x50: return Qt::Key_Left;
    case 0x51: return Qt::Key_Down;
    case 0x52: return Qt::Key_Up;
    case 0x53: return Qt::Key_NumLock;
    case 0x65: return Qt::Key_Menu;
    case 0x7f: return Qt::Key_VolumeMute;
    case 0x80: return Qt::Key_VolumeUp;
    case 0x81: return Qt::Key_VolumeDown;
    case 0xe0: case 0xe4: return Qt::Key_Control;
    case 0xe1: case 0xe5: return Qt::Key_Shift;
    case 0xe2: return Qt::Key_Alt;
    case 0xe6: return Qt::Key_AltGr;
    case 0xe3: case 0xe7: return Qt::Key_Meta;
    default: break;
    }
    // The keypad: its own keys (Num Lock off makes them navigation keys,
    // which the kernel already sends as such).
    if (usage >= 0x54 && usage <= 0x63) {
        *keypad = true;
        static const int kPad[] = { Qt::Key_Slash, Qt::Key_Asterisk, Qt::Key_Minus, Qt::Key_Plus, Qt::Key_Enter,
                                    Qt::Key_1, Qt::Key_2, Qt::Key_3, Qt::Key_4, Qt::Key_5, Qt::Key_6, Qt::Key_7,
                                    Qt::Key_8, Qt::Key_9, Qt::Key_0, Qt::Key_Period };
        return kPad[usage - 0x54];
    }
    // Punctuation: the character it types without Shift, as Qt's keys are.
    static const struct { uint16_t usage; int key; } kPunct[] = {
        { 0x2d, Qt::Key_Minus }, { 0x2e, Qt::Key_Equal }, { 0x2f, Qt::Key_BracketLeft },
        { 0x30, Qt::Key_BracketRight }, { 0x31, Qt::Key_Backslash }, { 0x33, Qt::Key_Semicolon },
        { 0x34, Qt::Key_Apostrophe }, { 0x35, Qt::Key_QuoteLeft }, { 0x36, Qt::Key_Comma },
        { 0x37, Qt::Key_Period }, { 0x38, Qt::Key_Slash }, { 0x64, Qt::Key_Backslash },
    };
    for (const auto &p : kPunct) {
        if (p.usage == usage)
            return p.key;
    }
    // Anything else that typed a character: that character.
    const QString t = QString::fromUtf8(text, qstrnlen(text, 8));
    if (!t.isEmpty() && t.at(0).unicode() >= 0x20)
        return t.at(0).toUpper().unicode();
    return Qt::Key_unknown;
}

// ---- The window ----

QZandexWindow::QZandexWindow(QWindow *window)
    : QPlatformWindow(window), m_popup(isPopupType(window))
{
    QRect rect = initialGeometry(window, window->geometry(), 640, 480);
    if (!m_popup) {
        // Within the screen's work area (the compositor places it).
        const QRect avail = QZandexIntegration::instance()->screen()->availableGeometry();
        rect.setWidth(qMin(rect.width(), avail.width() - 16));
        rect.setHeight(qMin(rect.height(), avail.height() - 56));
    }
    QPlatformWindow::setGeometry(rect);
    m_title = window->title();
}

QZandexWindow::~QZandexWindow()
{
    destroyNative();
}

QMargins QZandexWindow::frameMargins() const
{
    if (m_popup || (window()->windowStates() & Qt::WindowFullScreen))
        return QMargins();
    return QMargins(INSTANTOS_FRAME_LEFT, INSTANTOS_FRAME_TOP, INSTANTOS_FRAME_LEFT, INSTANTOS_FRAME_LEFT);
}

void QZandexWindow::createNative()
{
    if (m_handle)
        return;
    const QRect rect = geometry();
    instantos_window native = {};
    const QByteArray title = m_title.toUtf8();
    if (instantos_window_create_flags(&native, qMax(1, rect.width()), qMax(1, rect.height()),
                                      title.isEmpty() ? " " : title.constData(),
                                      m_popup ? INSTANTOS_WINDOW_POPUP : 0) != 0) {
        qWarning("zandex: the compositor made no window");
        return;
    }
    m_handle = native.window;
    m_queue = native.queue;
    m_queueFd = instantos_handle_fd(long(m_queue));
    if (m_queueFd >= 0) {
        m_notifier = new QSocketNotifier(m_queueFd, QSocketNotifier::Read, this);
        QObject::connect(m_notifier, &QSocketNotifier::activated, this, [this] { readEvents(); });
    } else {
        qWarning("zandex: cannot watch the window's events");
    }
    if (m_popup)
        instantos_popup_place(m_handle, rect.x(), rect.y(), rect.width(), rect.height());
    if (window()->windowStates() & Qt::WindowFullScreen)
        instantos_window_control(m_handle, INSTANTOS_CONTROL_REQUEST_FULLSCREEN);
}

void QZandexWindow::freeSurfaces()
{
    freeSurface(m_surface);
    m_surface = 0;
    m_pixels = nullptr;
    m_surfaceSize = QSize();
}

EGLSurface QZandexWindow::eglSurface(EGLDisplay display, EGLConfig config)
{
    if (m_eglSurface != EGL_NO_SURFACE)
        return m_eglSurface;
    if (!m_handle)
        return EGL_NO_SURFACE;   // not shown yet: Qt makes GL windows current once exposed
    const QSize size = geometry().size();
    m_eglNative.window = m_handle;
    m_eglNative.width = qMax(1, size.width());
    m_eglNative.height = qMax(1, size.height());
    m_eglSurface = eglCreateWindowSurface(display, config, reinterpret_cast<EGLNativeWindowType>(&m_eglNative), nullptr);
    if (m_eglSurface == EGL_NO_SURFACE) {
        qWarning("zandex: eglCreateWindowSurface failed (0x%x)", eglGetError());
        return EGL_NO_SURFACE;
    }
    m_eglDisplay = display;
    ZDEBUG("window %lu: EGL surface %dx%d", (unsigned long)m_handle, m_eglNative.width, m_eglNative.height);
    return m_eglSurface;
}

void QZandexWindow::destroyEglSurface()
{
    if (m_eglSurface == EGL_NO_SURFACE)
        return;
    if (eglGetCurrentSurface(EGL_DRAW) == m_eglSurface)
        eglMakeCurrent(m_eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, eglGetCurrentContext());
    eglDestroySurface(m_eglDisplay, m_eglSurface);
    m_eglSurface = EGL_NO_SURFACE;
}

void QZandexWindow::destroyNative()
{
    if (!m_handle)
        return;
    destroyEglSurface();
    delete m_notifier;
    m_notifier = nullptr;
    if (m_queueFd >= 0)
        ::close(m_queueFd);   // the fd owns the queue's handle
    else if (m_queue)
        instantos_syscall(INSTANTOS_WSYS_CLOSE, long(m_queue), 0, 0, 0, 0);
    instantos_syscall(INSTANTOS_WSYS_CLOSE, long(m_handle), 0, 0, 0, 0);
    m_queueFd = -1;
    m_queue = 0;
    m_handle = 0;
    freeSurfaces();
    if (g_under == window())
        g_under = nullptr;
}

void QZandexWindow::setVisible(bool visible)
{
    if (visible == m_visible)
        return;
    m_visible = visible;
    ZDEBUG("window %lu '%s' %s", (unsigned long)m_handle, qPrintable(window()->title()), visible ? "shown" : "hidden");
    if (visible) {
        createNative();
        if (m_popup && m_handle)
            instantos_window_control(m_handle, INSTANTOS_CONTROL_POPUP_SHOW);
        QWindowSystemInterface::handleExposeEvent(window(), QRect(QPoint(), geometry().size()));
        if (!m_popup)
            QWindowSystemInterface::handleFocusWindowChanged(window(), Qt::ActiveWindowFocusReason);
    } else {
        if (m_popup && m_handle) {
            instantos_window_control(m_handle, INSTANTOS_CONTROL_POPUP_HIDE);
        } else {
            destroyNative();
        }
        QWindowSystemInterface::handleExposeEvent(window(), QRegion());
    }
    QWindowSystemInterface::flushWindowSystemEvents();
}

void QZandexWindow::setGeometry(const QRect &rect)
{
    const QRect old = geometry();
    if (m_popup) {
        QPlatformWindow::setGeometry(rect);
        if (m_handle)
            instantos_popup_place(m_handle, rect.x(), rect.y(), rect.width(), rect.height());
        QWindowSystemInterface::handleGeometryChange(window(), rect);
        if (rect.size() != old.size() && m_visible)
            QWindowSystemInterface::handleExposeEvent(window(), QRect(QPoint(), rect.size()));
        return;
    }
    // Ordinary windows: the compositor places them; a new size is asked for
    // and taken when its Resized event comes (before the window is made, it
    // is the size it is made with).
    if (!m_handle) {
        QPlatformWindow::setGeometry(QRect(old.topLeft(), rect.size()));
        QWindowSystemInterface::handleGeometryChange(window(), geometry());
        return;
    }
    if (rect.size() != old.size() && rect.width() > 0 && rect.height() > 0)
        instantos_window_request_resize(m_handle, rect.width(), rect.height());
}

void QZandexWindow::setWindowTitle(const QString &title)
{
    m_title = title;
    if (m_handle) {
        const QByteArray utf8 = title.toUtf8();
        instantos_syscall(INSTANTOS_WSYS_WINDOW_SET_TITLE, long(m_handle), long(utf8.constData()), 0, 0, 0);
    }
}

void QZandexWindow::setWindowState(Qt::WindowStates state)
{
    if (m_popup || !m_handle)
        return;
    if (state & Qt::WindowMinimized) {
        instantos_window_control(m_handle, INSTANTOS_CONTROL_REQUEST_MINIMIZE);
        return;
    }
    instantos_window_control(m_handle, (state & Qt::WindowFullScreen) ? INSTANTOS_CONTROL_REQUEST_FULLSCREEN
                                                                      : INSTANTOS_CONTROL_REQUEST_WINDOWED);
}

void QZandexWindow::present(const QImage &image, const QRegion &region)
{
    if (!m_handle || image.isNull())
        return;
    const QSize size = image.size();
    bool whole = false;
    if (!m_surface || m_surfaceSize != size) {
        // A new surface: filled whole, then shown in place of the old one.
        const long surface = instantos_syscall(ZX_SYS_SURFACE_CREATE, size.width(), size.height(), ZX_FORMAT_BGRA8, 0, 0);
        if (instantos_failed(surface))
            return;
        const long mapped = instantos_syscall(ZX_SYS_SHARED_MAP, surface, 0, 0, 0, 0);
        if (instantos_failed(mapped) || !mapped) {
            freeSurface(surface);
            return;
        }
        const long old = m_surface;
        m_surface = surface;
        m_pixels = reinterpret_cast<uint32_t *>(mapped);
        m_surfaceSize = size;
        whole = true;
        for (int y = 0; y < size.height(); ++y)
            std::memcpy(m_pixels + size_t(y) * size.width(), image.constScanLine(y), size_t(size.width()) * 4);
        instantos_syscall(INSTANTOS_WSYS_WINDOW_ATTACH_SURFACE, long(m_handle), m_surface, 0, 0, 0);
        freeSurface(old);
        instantos_syscall(INSTANTOS_WSYS_SURFACE_COMMIT, m_surface, 0, 0,
                          (long(size.width()) << 32) | long(size.height()), 0);
    }
    if (whole)
        return;
    const QRect bounds(QPoint(), size);
    for (QRect r : region) {
        r = r.intersected(bounds);
        if (r.isEmpty())
            continue;
        for (int y = r.top(); y <= r.bottom(); ++y) {
            std::memcpy(m_pixels + size_t(y) * size.width() + r.x(),
                        reinterpret_cast<const uint32_t *>(image.constScanLine(y)) + r.x(), size_t(r.width()) * 4);
        }
        instantos_syscall(INSTANTOS_WSYS_SURFACE_COMMIT, m_surface, r.x(), r.y(),
                          (long(r.width()) << 32) | long(r.height()), 0);
    }
}

// ---- Events ----

void QZandexWindow::readEvents()
{
    QPointer<QZandexWindow> alive(this);
    const instantos_window native = { m_handle, m_queue };
    for (int i = 0; i < 256 && alive && m_handle; ++i) {
        instantos_event event;
        if (!instantos_window_next_event(&native, &event, 0))
            break;
        handleEvent(event);
    }
}

void QZandexWindow::handleEvent(const instantos_event &event)
{
    switch (event.type) {
    case INSTANTOS_EVENT_KEY:
        handleKey(event);
        break;
    case INSTANTOS_EVENT_POINTER:
        handlePointer(event);
        break;
    case INSTANTOS_EVENT_WINDOW:
        switch (event.window.action) {
        case INSTANTOS_WINDOW_FOCUS_GAINED:
            if (!m_popup)
                QWindowSystemInterface::handleFocusWindowChanged(window(), Qt::ActiveWindowFocusReason);
            break;
        case INSTANTOS_WINDOW_FOCUS_LOST:
            if (m_buttons) {
                // Let go of what was held: the release went elsewhere.
                const QPointF local = window()->mapFromGlobal(QCursor::pos());
                for (uint16_t bit = 1; bit <= 16; bit <<= 1) {
                    const Qt::MouseButton b = qtButton(bit);
                    if (m_buttons & b) {
                        m_buttons &= ~b;
                        QWindowSystemInterface::handleMouseEvent(window(), timestamp(), local, QCursor::pos(),
                                                                 m_buttons, b, QEvent::MouseButtonRelease);
                    }
                }
            }
            if (!m_popup && QGuiApplication::focusWindow() == window())
                QWindowSystemInterface::handleFocusWindowChanged(nullptr, Qt::ActiveWindowFocusReason);
            QZandexIntegration::instance()->setModifiers(Qt::NoModifier);
            break;
        case INSTANTOS_WINDOW_CLOSE_REQUESTED:
            QWindowSystemInterface::handleCloseEvent(window());
            break;
        case INSTANTOS_WINDOW_RESIZED:
        case INSTANTOS_WINDOW_MOVED: {
            if (m_popup)
                break;
            const bool full = window()->windowStates() & Qt::WindowFullScreen;
            QRect rect = geometry();
            // An ordinary window's x, y are its frame's; its content starts inside.
            rect.moveTopLeft(QPoint(event.window.x + INSTANTOS_FRAME_LEFT, event.window.y + INSTANTOS_FRAME_TOP));
            if (event.window.action == INSTANTOS_WINDOW_RESIZED && event.window.width > 0 && event.window.height > 0)
                rect.setSize(QSize(event.window.width, event.window.height));
            Q_UNUSED(full);
            const bool resized = rect.size() != geometry().size();
            QPlatformWindow::setGeometry(rect);
            // The next eglSwapBuffers makes a buffer of the new size.
            m_eglNative.width = qMax(1, rect.width());
            m_eglNative.height = qMax(1, rect.height());
            QWindowSystemInterface::handleGeometryChange(window(), rect);
            ZDEBUG("window %lu %s to %d,%d %dx%d", (unsigned long)m_handle,
                   event.window.action == INSTANTOS_WINDOW_RESIZED ? "resized" : "moved", rect.x(), rect.y(), rect.width(), rect.height());
            if (resized && m_visible)
                QWindowSystemInterface::handleExposeEvent(window(), QRect(QPoint(), rect.size()));
            break;
        }
        default:
            break;
        }
        break;
    default:
        break;
    }
}

void QZandexWindow::handleKey(const instantos_event &event)
{
    const uint16_t mods = event.key.modifiers;
    Qt::KeyboardModifiers qmods = qtModifiers(mods);
    QZandexIntegration::instance()->setModifiers(qmods);
    bool keypad = false;
    int key = qZandexKey(event.key.keycode, event.key.text, &keypad);
    if (keypad)
        qmods |= Qt::KeypadModifier;
    if (key == Qt::Key_Tab && (mods & ZX_MOD_SHIFT))
        key = Qt::Key_Backtab;
    // The text it typed (the kernel's layout); the editing keys' own
    // characters, as X11 gives them; none with Ctrl, Alt or Super.
    QString text;
    if (!(mods & (ZX_MOD_CONTROL | ZX_MOD_ALT | ZX_MOD_SUPER))) {
        text = QString::fromUtf8(event.key.text, qstrnlen(event.key.text, 8));
        if (text.isEmpty()) {
            switch (key) {
            case Qt::Key_Return: case Qt::Key_Enter: text = QStringLiteral("\r"); break;
            case Qt::Key_Tab: text = QStringLiteral("\t"); break;
            case Qt::Key_Backspace: text = QStringLiteral("\b"); break;
            case Qt::Key_Escape: text = QStringLiteral("\x1b"); break;
            case Qt::Key_Delete: text = QStringLiteral("\x7f"); break;
            default: break;
            }
        }
    }
    const bool release = event.key.action == INSTANTOS_KEY_RELEASE;
    const bool repeat = event.key.action == INSTANTOS_KEY_REPEAT;
    QWindowSystemInterface::handleExtendedKeyEvent(window(), timestamp(),
                                                   release ? QEvent::KeyRelease : QEvent::KeyPress, key, qmods,
                                                   event.key.keycode, quint32(key), mods, text, repeat);
}

void QZandexWindow::handlePointer(const instantos_event &event)
{
    const QPointF local(event.pointer.x, event.pointer.y);
    const QPointF global = local + QPointF(geometry().topLeft());
    const Qt::KeyboardModifiers mods = QZandexIntegration::instance()->modifiers();
    if (g_under != window()) {
        if (g_under)
            QWindowSystemInterface::handleLeaveEvent(g_under);
        g_under = window();
        QWindowSystemInterface::handleEnterEvent(window(), local, global);
    }
    if (event.pointer.action == ZX_POINTER_SCROLL) {
        // Positive is away from the user, as Qt's.
        const QPoint angle(-event.pointer.delta_x * 120, event.pointer.delta_y * 120);
        QWindowSystemInterface::handleWheelEvent(window(), timestamp(), local, global, QPoint(), angle, mods);
        return;
    }
    const Qt::MouseButtons now = qtButtons(event.pointer.buttons);
    if (event.pointer.action == ZX_POINTER_BUTTON && now != m_buttons) {
        // One event per button that changed: releases first.
        for (int pass = 0; pass < 2; ++pass) {
            for (uint16_t bit = 1; bit <= 16; bit <<= 1) {
                const Qt::MouseButton b = qtButton(bit);
                const bool was = m_buttons & b, is = now & b;
                if (was == is || (pass == 0) != was)
                    continue;
                m_buttons = is ? (m_buttons | b) : (m_buttons & ~b);
                QWindowSystemInterface::handleMouseEvent(window(), timestamp(), local, global, m_buttons, b,
                                                         is ? QEvent::MouseButtonPress : QEvent::MouseButtonRelease,
                                                         mods);
            }
        }
        return;
    }
    m_buttons = now;
    QWindowSystemInterface::handleMouseEvent(window(), timestamp(), local, global, m_buttons, Qt::NoButton,
                                             QEvent::MouseMove, mods);
}

// ---- The backing store ----

void QZandexBackingStore::resize(const QSize &size, const QRegion &)
{
    const QImage::Format format = window()->format().hasAlpha() ? QImage::Format_ARGB32_Premultiplied
                                                                : QImage::Format_RGB32;
    if (m_image.size() != size || m_image.format() != format)
        m_image = QImage(size, format);
}

void QZandexBackingStore::flush(QWindow *window, const QRegion &region, const QPoint &offset)
{
    auto *platform = static_cast<QZandexWindow *>(window->handle());
    if (!platform)
        return;
    if (debugOn()) {
        const QRect b = region.boundingRect();
        ZDEBUG("flush '%s' %d rects, bounds %d,%d %dx%d, offset %d,%d", qPrintable(window->title()), int(region.rectCount()),
               b.x(), b.y(), b.width(), b.height(), offset.x(), offset.y());
    }
    if (offset.isNull()) {
        platform->present(m_image, region);
        return;
    }
    // A child window's part of the picture (not used by top-level windows).
    const QRect part(offset, window->size());
    platform->present(m_image.copy(part), region);
}

QT_END_NAMESPACE
