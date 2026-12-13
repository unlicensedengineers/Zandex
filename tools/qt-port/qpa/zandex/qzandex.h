// Copyright (C) 2026 Unlicensed Engineers. SPDX-License-Identifier: GPL-2.0-only
//
// Qt's platform plugin for Zandex ("zandex", tools/qt-port/README.md): every
// QWindow is a compositor window (a popup for menus, drop-down lists and
// tooltips) drawn from a raster backing store into a shared-memory surface;
// events come from the window's queue, watched as an fd by Qt's own event
// dispatcher. Fonts are FreeType's over /System/Assets/fonts. OpenGL (ES) is
// Mesa's EGL on the InstantOS platform: a GL window's frames are buffers the
// compositor shows as they are (dma-bufs on the GPU, softpipe's otherwise).

#pragma once

#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QScopedPointer>
#include <QtCore/QSocketNotifier>
#include <QtGui/QImage>
#include <QtGui/private/qfreetypefontdatabase_p.h>
#include <qpa/qplatformbackingstore.h>
#include <qpa/qplatformclipboard.h>
#include <qpa/qplatformintegration.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qplatformservices.h>
#include <qpa/qplatformwindow.h>

#include <instantos/window.h>
#include <EGL/egl.h>

QT_BEGIN_NAMESPACE

class QZandexScreen : public QPlatformScreen
{
public:
    QZandexScreen();
    QRect geometry() const override { return m_geometry; }
    QRect availableGeometry() const override;
    int depth() const override { return 32; }
    QImage::Format format() const override { return QImage::Format_RGB32; }
    QSizeF physicalSize() const override;
    QDpi logicalDpi() const override { return QDpi(96, 96); }
    qreal refreshRate() const override { return 60; }
    QString name() const override { return QStringLiteral("Zandex"); }

private:
    QRect m_geometry;
};

class QZandexWindow : public QObject, public QPlatformWindow
{
public:
    explicit QZandexWindow(QWindow *window);
    ~QZandexWindow() override;

    void setGeometry(const QRect &rect) override;
    void setVisible(bool visible) override;
    void setWindowTitle(const QString &title) override;
    void setWindowState(Qt::WindowStates state) override;
    void raise() override {}
    void lower() override {}
    void requestActivateWindow() override {}
    bool isExposed() const override { return m_visible && m_handle; }
    QMargins frameMargins() const override;
    // winId() is QPlatformWindow's (stable, never 0): Qt caches it when a widget is
    // made, before the compositor window exists (m_handle is made at the
    // first show), and a 0 there made every child widget's repaint unflushed.
    bool setMouseGrabEnabled(bool) override { return true; }
    bool setKeyboardGrabEnabled(bool) override { return true; }
    void propagateSizeHints() override {}

    bool isPopup() const { return m_popup; }
    uint64_t handle() const { return m_handle; }
    // The backing store's picture of the window: it goes up (rects of it).
    void present(const QImage &image, const QRegion &region);
    // An OpenGL window's EGL surface (made at the first makeCurrent once the
    // compositor window exists), its native window kept at the window's size.
    EGLSurface eglSurface(EGLDisplay display, EGLConfig config);

private:
    void createNative();
    void destroyNative();
    void readEvents();
    void handleEvent(const instantos_event &event);
    void handleKey(const instantos_event &event);
    void handlePointer(const instantos_event &event);
    void freeSurfaces();
    void destroyEglSurface();

    bool m_popup = false;
    bool m_visible = false;
    uint64_t m_handle = 0;
    uint64_t m_queue = 0;
    int m_queueFd = -1;
    QSocketNotifier *m_notifier = nullptr;
    long m_surface = 0;   // the surface the window shows
    uint32_t *m_pixels = nullptr;
    QSize m_surfaceSize;
    QString m_title;
    Qt::MouseButtons m_buttons;
    bool m_entered = false;
    instantos_egl_window m_eglNative = {};
    EGLSurface m_eglSurface = EGL_NO_SURFACE;
    EGLDisplay m_eglDisplay = EGL_NO_DISPLAY;
};

class QZandexBackingStore : public QPlatformBackingStore
{
public:
    explicit QZandexBackingStore(QWindow *window) : QPlatformBackingStore(window) {}
    QPaintDevice *paintDevice() override { return &m_image; }
    void flush(QWindow *window, const QRegion &region, const QPoint &offset) override;
    void resize(const QSize &size, const QRegion &staticContents) override;
    QImage toImage() const override { return m_image; }

private:
    QImage m_image;
};

class QZandexClipboard : public QPlatformClipboard
{
public:
    QMimeData *mimeData(QClipboard::Mode mode = QClipboard::Clipboard) override;
    void setMimeData(QMimeData *data, QClipboard::Mode mode = QClipboard::Clipboard) override;
    bool supportsMode(QClipboard::Mode mode) const override { return mode == QClipboard::Clipboard; }
    bool ownsMode(QClipboard::Mode) const override { return false; }

private:
    QScopedPointer<QMimeData> m_read;
    uint64_t m_readSequence = ~uint64_t(0);
};

class QZandexServices : public QPlatformServices
{
public:
    bool openUrl(const QUrl &url) override;
    bool openDocument(const QUrl &url) override;
};

class QZandexFontDatabase : public QFreeTypeFontDatabase
{
public:
    void populateFontDatabase() override;
    QFont defaultFont() const override;
    QStringList fallbacksForFamily(const QString &family, QFont::Style style, QFont::StyleHint styleHint,
                                   QFontDatabasePrivate::ExtendedScript script) const override;
};

class QZandexIntegration : public QPlatformIntegration
{
public:
    QZandexIntegration();
    ~QZandexIntegration() override;

    void initialize() override;
    bool hasCapability(Capability cap) const override;
    QPlatformWindow *createPlatformWindow(QWindow *window) const override;
    QPlatformBackingStore *createPlatformBackingStore(QWindow *window) const override;
    QPlatformOpenGLContext *createPlatformOpenGLContext(QOpenGLContext *context) const override;
    QPlatformOffscreenSurface *createPlatformOffscreenSurface(QOffscreenSurface *surface) const override;
    // Mesa's EGL display (its default platform is InstantOS's), set up when
    // first asked for; EGL_NO_DISPLAY when there is none.
    EGLDisplay eglDisplay() const;
    QAbstractEventDispatcher *createEventDispatcher() const override;
    QPlatformFontDatabase *fontDatabase() const override { return m_fonts.data(); }
    QPlatformClipboard *clipboard() const override { return m_clipboard.data(); }
    QPlatformServices *services() const override { return m_services.data(); }
    Qt::KeyboardModifiers queryKeyboardModifiers() const override;

    static QZandexIntegration *instance();
    QZandexScreen *screen() const { return m_screen; }
    Qt::KeyboardModifiers modifiers() const { return m_modifiers; }
    void setModifiers(Qt::KeyboardModifiers m) { m_modifiers = m; }

private:
    QZandexScreen *m_screen = nullptr;
    QScopedPointer<QZandexFontDatabase> m_fonts;
    QScopedPointer<QZandexClipboard> m_clipboard;
    QScopedPointer<QZandexServices> m_services;
    Qt::KeyboardModifiers m_modifiers;
    mutable EGLDisplay m_eglDisplay = EGL_NO_DISPLAY;
    mutable bool m_eglTried = false;
};

// Key codes (USB HID usages) to Qt::Key.
int qZandexKey(uint16_t usage, const char *text, bool *keypad);

QT_END_NAMESPACE
