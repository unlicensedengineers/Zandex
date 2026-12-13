// Copyright (C) 2026 Unlicensed Engineers. SPDX-License-Identifier: GPL-2.0-only
//
// The integration (the screen, fonts, the clipboard, opening links) of the
// zandex platform plugin; windows are qzandexwindow.cpp.

#include "qzandex.h"

#include <cstdio>

#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMimeData>
#include <QtCore/QProcess>
#include <QtCore/QUrl>
#include <QtGui/QFont>
#include <QtGui/QOffscreenSurface>
#include <QtGui/QOpenGLContext>
#include <QtGui/private/qeglpbuffer_p.h>
#include <QtGui/private/qeglplatformcontext_p.h>
#include <QtGui/private/qgenericunixeventdispatcher_p.h>
#include <QtGui/private/qguiapplication_p.h>
#include <qpa/qwindowsysteminterface.h>

#include <instantos/clipboard.h>

QT_BEGIN_NAMESPACE

using namespace Qt::StringLiterals;

namespace {

enum { ZX_SYS_FB_INFO = 18 };

struct FbInfo {
    uint64_t addr;
    uint32_t width, height, pitch, pixelFormat;
    uint64_t size;
    uint32_t redMask, greenMask, blueMask;
};

QZandexIntegration *g_integration = nullptr;

// The taskbar's height and margin (the compositor's work area): windows do
// not go under it.
constexpr int kTaskbarReserve = 52 + 12 + 12;

} // namespace

// ---- The screen ----

QZandexScreen::QZandexScreen()
{
    FbInfo fb = {};
    m_geometry = QRect(0, 0, 1280, 720);
    if (!instantos_failed(instantos_syscall(ZX_SYS_FB_INFO, long(&fb), 0, 0, 0, 0)) && fb.width && fb.height)
        m_geometry = QRect(0, 0, int(fb.width), int(fb.height));
}

QRect QZandexScreen::availableGeometry() const
{
    QRect r = m_geometry;
    r.setHeight(qMax(100, r.height() - kTaskbarReserve));
    return r;
}

QSizeF QZandexScreen::physicalSize() const
{
    // 96 dpi.
    return QSizeF(m_geometry.width() * 25.4 / 96.0, m_geometry.height() * 25.4 / 96.0);
}

// ---- Fonts ----

void QZandexFontDatabase::populateFontDatabase()
{
    QString dirPath = qEnvironmentVariable("QT_QPA_FONTDIR");
    if (dirPath.isEmpty())
        dirPath = u"/System/Assets/fonts"_s;
    const QStringList filters = { u"*.ttf"_s, u"*.otf"_s, u"*.ttc"_s, u"*.otc"_s };
    QStringList dirs = { dirPath };
    // The user's own fonts too.
    const QString home = qEnvironmentVariable("HOME");
    if (!home.isEmpty())
        dirs << home + u"/.local/share/fonts"_s;
    for (const QString &d : std::as_const(dirs)) {
        const auto files = QDir(d).entryInfoList(filters, QDir::Files);
        for (const QFileInfo &fi : files)
            QFreeTypeFontDatabase::addTTFile(QByteArray(), QFile::encodeName(fi.absoluteFilePath()));
    }
}

QFont QZandexFontDatabase::defaultFont() const
{
    // Inter 13 px, the desktop's own text.
    QFont font(u"Inter"_s);
    font.setPixelSize(13);
    return font;
}

QStringList QZandexFontDatabase::fallbacksForFamily(const QString &family, QFont::Style style,
                                                    QFont::StyleHint styleHint,
                                                    QFontDatabasePrivate::ExtendedScript script) const
{
    // The UI library's order (ilibcxx's font.cpp, kFallbacks).
    QStringList list = QFreeTypeFontDatabase::fallbacksForFamily(family, style, styleHint, script);
    const QStringList ours = {
        u"Inter"_s, u"Noto Sans"_s, u"JetBrains Mono"_s, u"Noto Sans Symbols 2"_s, u"Noto Sans Symbols"_s,
        u"Noto Sans Math"_s, u"Noto Sans Armenian"_s, u"Noto Sans Georgian"_s, u"Noto Sans Thai"_s,
        u"Noto Sans CJK SC"_s, u"Noto Sans CJK JP"_s, u"Noto Sans CJK KR"_s, u"Noto Sans CJK TC"_s,
        u"Noto Emoji"_s,
    };
    for (const QString &f : ours) {
        if (!list.contains(f) && f.compare(family, Qt::CaseInsensitive) != 0)
            list << f;
    }
    return list;
}

// ---- The clipboard (the kernel's, <instantos/clipboard.h>) ----

QMimeData *QZandexClipboard::mimeData(QClipboard::Mode mode)
{
    if (mode != QClipboard::Clipboard)
        return nullptr;
    const uint64_t sequence = ic_sequence();
    if (m_read && sequence == m_readSequence)
        return m_read.data();
    m_read.reset(new QMimeData);
    m_readSequence = sequence;
    static const char *const kMimes[] = { "text/plain", "image/png", "text/html", "text/uri-list" };
    for (const char *mime : kMimes) {
        const int64_t size = ic_get(0, mime, nullptr, 0);
        if (size <= 0)
            continue;
        QByteArray bytes(qsizetype(size), Qt::Uninitialized);
        const int64_t got = ic_get(0, mime, bytes.data(), uint64_t(size));
        if (got <= 0)
            continue;
        bytes.resize(qsizetype(got));
        if (qstrcmp(mime, "text/plain") == 0)
            m_read->setText(QString::fromUtf8(bytes));
        else if (qstrcmp(mime, "image/png") == 0)
            m_read->setImageData(QImage::fromData(bytes, "PNG"));
        else
            m_read->setData(QString::fromLatin1(mime), bytes);
    }
    return m_read.data();
}

void QZandexClipboard::setMimeData(QMimeData *data, QClipboard::Mode mode)
{
    if (mode != QClipboard::Clipboard)
        return;
    QScopedPointer<QMimeData> owned(data);   // ours now (QPlatformClipboard's contract)
    if (!data) {
        ic_clear();
        emitChanged(mode);
        return;
    }
    QByteArray text, png, html, uris;
    ic_format formats[IC_MAX_FORMATS];
    uint32_t count = 0;
    if (data->hasText()) {
        text = data->text().toUtf8();
        formats[count++] = { "text/plain", text.constData(), uint64_t(text.size()) };
    }
    if (data->hasImage()) {
        const QImage image = qvariant_cast<QImage>(data->imageData());
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.isNull() && image.save(&buffer, "PNG"))
            formats[count++] = { "image/png", png.constData(), uint64_t(png.size()) };
    }
    if (data->hasHtml() && count < IC_MAX_FORMATS) {
        html = data->html().toUtf8();
        formats[count++] = { "text/html", html.constData(), uint64_t(html.size()) };
    }
    if (data->hasUrls() && count < IC_MAX_FORMATS) {
        for (const QUrl &u : data->urls())
            uris += u.toEncoded() + "\r\n";
        formats[count++] = { "text/uri-list", uris.constData(), uint64_t(uris.size()) };
    }
    if (count)
        ic_set(formats, count);
    m_read.reset();
    emitChanged(mode);
}

// ---- Opening links and files ----

namespace {

bool spawnDetached(const QStringList &argv)
{
    // Detached (Qt forks twice), so nothing is left to reap.
    return QProcess::startDetached(argv.first(), argv.mid(1));
}

QString firstExisting(const QStringList &paths)
{
    for (const QString &p : paths) {
        if (QFileInfo::exists(p))
            return p;
    }
    return QString();
}

} // namespace

bool QZandexServices::openUrl(const QUrl &url)
{
    if (url.isLocalFile())
        return openDocument(url);
    // The web: the browsers there are (their bundles), Ladybird first.
    const QString home = qEnvironmentVariable("HOME");
    const QString browser = firstExisting({ u"/Apps/Ladybird/ladybird.app"_s, home + u"/Apps/Ladybird/ladybird.app"_s,
                                            u"/Apps/Chromium/stuff/bin/chromium"_s,
                                            home + u"/Apps/Chromium/stuff/bin/chromium"_s, u"/bin/netsurf"_s });
    return !browser.isEmpty() && spawnDetached({ browser, url.toString() });
}

bool QZandexServices::openDocument(const QUrl &url)
{
    const QString path = url.toLocalFile();
    if (path.isEmpty())
        return false;
    // Folders (and files at their folder) in Files; text in Notepad.
    const QFileInfo fi(path);
    if (!fi.isDir()) {
        static const QStringList kText = { u"txt"_s, u"log"_s, u"json"_s, u"cfg"_s, u"conf"_s, u"ini"_s,
                                           u"toml"_s, u"md"_s, u"properties"_s, u"xml"_s, u"yml"_s, u"yaml"_s };
        if (kText.contains(fi.suffix().toLower()) && QFileInfo::exists(u"/Apps/Notepad/notepad.app"_s))
            return spawnDetached({ u"/Apps/Notepad/notepad.app"_s, path });
    }
    const QString files = firstExisting({ u"/Apps/Files/files.app"_s, u"/bin/file-browser"_s });
    return !files.isEmpty() && spawnDetached({ files, path });
}

// ---- The integration ----

QZandexIntegration::QZandexIntegration()
{
    g_integration = this;
    m_fonts.reset(new QZandexFontDatabase);
    m_clipboard.reset(new QZandexClipboard);
    m_services.reset(new QZandexServices);
}

QZandexIntegration::~QZandexIntegration()
{
    if (m_screen)
        QWindowSystemInterface::handleScreenRemoved(m_screen);
    g_integration = nullptr;
}

QZandexIntegration *QZandexIntegration::instance()
{
    return g_integration;
}

void QZandexIntegration::initialize()
{
    m_screen = new QZandexScreen;
    QWindowSystemInterface::handleScreenAdded(m_screen, true);
}

// Not PaintEvents: the plugin sends expose events only, and Qt makes the paint
// events from them (QOpenGLWindow and other QPaintDeviceWindows paint on those).
bool QZandexIntegration::hasCapability(Capability cap) const
{
    switch (cap) {
    case ThreadedPixmaps:
    case MultipleWindows:
    case NonFullScreenWindows:
    case ApplicationState:
        return true;
    case OpenGL:
    case ThreadedOpenGL:
    case RasterGLSurface:
        return eglDisplay() != EGL_NO_DISPLAY;
    default:
        return QPlatformIntegration::hasCapability(cap);
    }
}

QPlatformWindow *QZandexIntegration::createPlatformWindow(QWindow *window) const
{
    return new QZandexWindow(window);
}

QPlatformBackingStore *QZandexIntegration::createPlatformBackingStore(QWindow *window) const
{
    return new QZandexBackingStore(window);
}

namespace {

class QZandexGLContext : public QEGLPlatformContext
{
public:
    using QEGLPlatformContext::QEGLPlatformContext;

protected:
    EGLSurface eglSurfaceForPlatformSurface(QPlatformSurface *surface) override
    {
        if (surface->surface()->surfaceClass() == QSurface::Window)
            return static_cast<QZandexWindow *>(surface)->eglSurface(eglDisplay(), eglConfig());
        return static_cast<QEGLPbuffer *>(surface)->pbuffer();
    }
};

} // namespace

EGLDisplay QZandexIntegration::eglDisplay() const
{
    if (!m_eglTried) {
        m_eglTried = true;
        EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        EGLint major = 0, minor = 0;
        if (display != EGL_NO_DISPLAY && eglInitialize(display, &major, &minor)) {
            m_eglDisplay = display;
            if (qEnvironmentVariableIsSet("ZANDEX_QPA_DEBUG"))
                std::fprintf(stderr, "[zandex] EGL %d.%d: %s\n", major, minor, eglQueryString(display, EGL_VENDOR));
        } else {
            qWarning("zandex: no EGL display: OpenGL is off");
        }
    }
    return m_eglDisplay;
}

QPlatformOpenGLContext *QZandexIntegration::createPlatformOpenGLContext(QOpenGLContext *context) const
{
    const EGLDisplay display = eglDisplay();
    if (display == EGL_NO_DISPLAY)
        return nullptr;
    QSurfaceFormat format = context->format();
    if (format.renderableType() == QSurfaceFormat::DefaultRenderableType)
        format.setRenderableType(QSurfaceFormat::OpenGLES);   // Qt here is built for ES 2/3
    return new QZandexGLContext(format, context->shareHandle(), display);
}

QPlatformOffscreenSurface *QZandexIntegration::createPlatformOffscreenSurface(QOffscreenSurface *surface) const
{
    const EGLDisplay display = eglDisplay();
    if (display == EGL_NO_DISPLAY)
        return nullptr;
    return new QEGLPbuffer(display, surface->requestedFormat(), surface);
}

QAbstractEventDispatcher *QZandexIntegration::createEventDispatcher() const
{
    return createUnixEventDispatcher();
}

Qt::KeyboardModifiers QZandexIntegration::queryKeyboardModifiers() const
{
    return m_modifiers;
}

QT_END_NAMESPACE
