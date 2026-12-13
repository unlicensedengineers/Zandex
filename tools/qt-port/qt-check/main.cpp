// qt-check: a Qt Widgets window for tools/qt-port/check.py to drive over QMP.
// It prints what it sees as "[qtcheck] ..." lines on stdout (the test's
// /autorun.sh sends them to the serial log): the platform, the screen, each
// click, the text typed, the combo box's choice (a popup window), a menu
// action, a resize and the clipboard. --quit-after S exits after S seconds.
// Before the window: an SVG icon through the svg image plugin and, with
// --fetch URL, an https request through QNetworkAccessManager (OpenSSL).

#include <QtCore/QEventLoop>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QSslSocket>
#include <QtGui/QClipboard>
#include <QtGui/QCloseEvent>
#include <QtGui/QFontDatabase>
#include <QtGui/QGuiApplication>
#include <QtGui/QScreen>
#include <QtWidgets/QApplication>
#include <QtGui/QOpenGLFunctions>
#include <QtOpenGL/QOpenGLWindow>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <cstdio>

static void say(const QString &s)
{
    std::printf("[qtcheck] %s\n", s.toUtf8().constData());
    std::fflush(stdout);
}

class Window : public QMainWindow
{
public:
    Window()
    {
        setWindowTitle(QStringLiteral("Qt check"));
        auto *menu = menuBar()->addMenu(QStringLiteral("&File"));
        menu->addAction(QStringLiteral("&Hello"), this, [] { say(QStringLiteral("menu hello")); });
        menu->addAction(QStringLiteral("&Quit"), this, [] { say(QStringLiteral("menu quit")); qApp->quit(); });

        auto *body = new QWidget;
        auto *v = new QVBoxLayout(body);
        // A block of colour the checker finds on screendumps.
        mark = new QLabel;
        mark->setFixedHeight(60);
        mark->setStyleSheet(QStringLiteral("background: #12c48b;"));
        v->addWidget(mark);
        auto *label = new QLabel(QStringLiteral("Qt on Zandex: äöü · 日本語"));
        v->addWidget(label);
        edit = new QLineEdit;
        edit->setPlaceholderText(QStringLiteral("type here"));
        connect(edit, &QLineEdit::returnPressed, this, [this] { say(QStringLiteral("text ") + edit->text()); });
        v->addWidget(edit);
        combo = new QComboBox;
        combo->addItems({ QStringLiteral("alpha"), QStringLiteral("beta"), QStringLiteral("gamma") });
        connect(combo, &QComboBox::currentTextChanged, this, [](const QString &t) { say(QStringLiteral("combo ") + t); });
        v->addWidget(combo);
        button = new QPushButton(QStringLiteral("Click me"));
        button->setToolTip(QStringLiteral("A tooltip"));
        connect(button, &QPushButton::clicked, this, [this] {
            say(QStringLiteral("clicked"));
            QGuiApplication::clipboard()->setText(QStringLiteral("from qt: ") + edit->text());
            say(QStringLiteral("copied"));
        });
        v->addWidget(button);
        grow = new QPushButton(QStringLiteral("Grow"));
        connect(grow, &QPushButton::clicked, this, [this] { resize(width() + 100, height() + 60); });
        v->addWidget(grow);
        v->addStretch();
        setCentralWidget(body);
        resize(480, 400);
    }

    // Where each part is on the screen, for the checker to click.
    void tellGeometry()
    {
        const QRect f = frameGeometry();
        say(QStringLiteral("geom frame %1 %2 %3 %4").arg(f.x()).arg(f.y()).arg(f.width()).arg(f.height()));
        const QList<QPair<const char *, QWidget *>> parts = {
            { "mark", mark }, { "edit", edit }, { "combo", combo }, { "button", button }, { "grow", grow } };
        for (const auto &p : parts) {
            const QPoint o = p.second->mapToGlobal(QPoint());
            say(QStringLiteral("geom %1 %2 %3 %4 %5").arg(QLatin1String(p.first)).arg(o.x()).arg(o.y())
                    .arg(p.second->width()).arg(p.second->height()));
        }
    }

protected:
    void resizeEvent(QResizeEvent *e) override
    {
        QMainWindow::resizeEvent(e);
        say(QStringLiteral("size %1x%2").arg(width()).arg(height()));
    }

    void closeEvent(QCloseEvent *e) override
    {
        say(QStringLiteral("close"));
        QMainWindow::closeEvent(e);
    }

private:
    QLabel *mark;
    QLineEdit *edit;
    QComboBox *combo;
    QPushButton *button;
    QPushButton *grow;
};

// --gl: an OpenGL window (Mesa's EGL through the zandex platform), cleared to
// teal with a red square in the middle, read back once, then animated so the
// frames go on; "gl ..." lines say what it got.
class GlWindow : public QOpenGLWindow, protected QOpenGLFunctions
{
public:
    int frames = 0;

protected:
    void initializeGL() override
    {
        initializeOpenGLFunctions();
        say(QStringLiteral("gl context %1, renderer %2, version %3")
                .arg(context()->isOpenGLES() ? QStringLiteral("ES") : QStringLiteral("desktop"))
                .arg(reinterpret_cast<const char *>(glGetString(GL_RENDERER)))
                .arg(reinterpret_cast<const char *>(glGetString(GL_VERSION))));
    }
    void paintGL() override
    {
        glClearColor(0x2a / 255.f, 0x9d / 255.f, 0x8f / 255.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        const int w = width() * devicePixelRatio(), h = height() * devicePixelRatio();
        glEnable(GL_SCISSOR_TEST);
        glScissor(w / 2 - 40, h / 2 - 40, 80, 80);
        glClearColor(1.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        if (frames == 0) {
            unsigned char centre[4] = {}, corner[4] = {};
            glReadPixels(w / 2, h / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, centre);
            glReadPixels(4, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, corner);
            say(QStringLiteral("gl drawn %1x%2 centre=%3 corner=%4")
                    .arg(w).arg(h)
                    .arg(QString::asprintf("%02x%02x%02x", centre[0], centre[1], centre[2]))
                    .arg(QString::asprintf("%02x%02x%02x", corner[0], corner[1], corner[2])));
        }
        ++frames;
        update();   // the next frame (paced by the compositor)
    }
};

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    say(QStringLiteral("platform ") + QGuiApplication::platformName());
    const QRect g = QGuiApplication::primaryScreen()->geometry();
    say(QStringLiteral("screen %1x%2").arg(g.width()).arg(g.height()));
    say(QStringLiteral("fonts %1, default %2").arg(QFontDatabase::families().size()).arg(app.font().family()));
    const QString clip = QGuiApplication::clipboard()->text();
    say(QStringLiteral("clipboard at start: ") + clip.left(40));

    // An icon of the system (24-unit SVG), drawn at 64 px.
    {
        QImageReader reader(QStringLiteral("/System/Assets/icons/folder.svg"));
        reader.setScaledSize(QSize(64, 64));
        const QImage icon = reader.read();
        int painted = 0;
        for (int y = 0; y < icon.height(); ++y)
            for (int x = 0; x < icon.width(); ++x)
                painted += qAlpha(icon.pixel(x, y)) > 0;
        say(QStringLiteral("svg %1x%2 %3 painted (%4)").arg(icon.width()).arg(icon.height()).arg(painted)
                .arg(reader.errorString()));
    }
    const int fetch = app.arguments().indexOf(QStringLiteral("--fetch"));
    if (fetch > 0 && fetch + 1 < app.arguments().size()) {
        say(QStringLiteral("tls %1, %2").arg(QSslSocket::supportsSsl() ? QStringLiteral("yes") : QStringLiteral("no"))
                .arg(QSslSocket::sslLibraryVersionString()));
        QNetworkAccessManager net;
        QNetworkReply *reply = net.get(QNetworkRequest(QUrl(app.arguments().at(fetch + 1))));
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(60000, &loop, &QEventLoop::quit);
        loop.exec();
        const QByteArray body = reply->readAll();
        say(QStringLiteral("fetch %1 status %2, %3 bytes, %4")
                .arg(reply->isFinished() ? QStringLiteral("done") : QStringLiteral("timeout"))
                .arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt())
                .arg(body.size())
                .arg(reply->error() == QNetworkReply::NoError ? QStringLiteral("ok") : reply->errorString()));
        reply->deleteLater();
    }
    if (app.arguments().contains(QStringLiteral("--gl"))) {
        GlWindow gl;
        gl.setTitle(QStringLiteral("Qt OpenGL"));
        gl.resize(400, 300);
        gl.show();
        say(QStringLiteral("gl shown"));
        QTimer::singleShot(8000, &gl, [&gl] { say(QStringLiteral("gl frames %1 in 8 s").arg(gl.frames)); });
        const int quitGl = app.arguments().indexOf(QStringLiteral("--quit-after"));
        if (quitGl > 0 && quitGl + 1 < app.arguments().size())
            QTimer::singleShot(app.arguments().at(quitGl + 1).toInt() * 1000, &app, &QApplication::quit);
        const int r = app.exec();
        say(QStringLiteral("exit %1").arg(r));
        return r;
    }
    Window w;
    w.show();
    say(QStringLiteral("shown"));
    QTimer::singleShot(1500, &w, [&w] { w.tellGeometry(); });
    const int quit = app.arguments().indexOf(QStringLiteral("--quit-after"));
    if (quit > 0 && quit + 1 < app.arguments().size())
        QTimer::singleShot(app.arguments().at(quit + 1).toInt() * 1000, &app, &QApplication::quit);
    const int r = app.exec();
    say(QStringLiteral("exit %1").arg(r));
    return r;
}
