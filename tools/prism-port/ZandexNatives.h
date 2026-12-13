// Zandex (tools/prism-port/patch-prism.py puts this in launcher/minecraft):
// Mojang's natives are glibc builds. LWJGL and JNA built for Zandex come from
// the Store's lwjgl-natives and jna items, lib/lwjgl/VERSION and
// lib/jna/VERSION under ~/.local (one account's) or /usr (everyone's).
#pragma once

#include <QDir>
#include <QFile>
#include <algorithm>
#include <QList>
#include <QString>
#include <QStringList>

#include "minecraft/Library.h"

namespace zandex {

inline QString findLibDir(const QString& rel)
{
    for (const QString& prefix : { QDir::homePath() + "/.local", QStringLiteral("/usr") }) {
        QDir dir(prefix + "/lib/" + rel);
        if (dir.exists())
            return dir.absolutePath();
    }
    return {};
}

// One of Mojang's LWJGL natives jars (lwjgl-glfw-3.3.3-natives-linux.jar ...):
// glibc builds, which LWJGL would take from the classpath before
// org.lwjgl.librarypath.
inline bool isMojangNativesJar(const QString& jar)
{
    return jar.contains("/org/lwjgl/") && jar.section('/', -1).contains("-natives-");
}

// The natives for LWJGL VERSION: its own (3.4.3-mojang takes 3.4.3's), else
// the nearest there are (3.4.x: 3.4.3, older: 3.3.3); USED says which.
inline QString lwjglDir(const QString& version, QString* used = nullptr)
{
    QString want = version.section('-', 0, 0);
    QString dir = findLibDir("lwjgl/" + want);
    if (dir.isEmpty()) {
        want = want.startsWith("3.4.") ? QStringLiteral("3.4.3") : QStringLiteral("3.3.3");
        dir = findLibDir("lwjgl/" + want);
    }
    if (used)
        *used = want;
    return dir;
}

// The JVM arguments: org.lwjgl.librarypath (LWJGL looks there first) and
// jna.boot.library.path for the JNA the game ships (5.19.1-mojang: 5.19.1's).
inline QStringList nativeArguments(const QString& lwjglVersion, const QList<LibraryPtr>& libraries)
{
    QStringList args;
    if (!lwjglVersion.isEmpty()) {
        QString dir = lwjglDir(lwjglVersion);
        if (!dir.isEmpty())
            args << "-Dorg.lwjgl.librarypath=" + dir;
    }
    for (const auto& lib : libraries) {
        if (lib->rawName().groupId() != "net.java.dev.jna" || lib->artifactId() != "jna")
            continue;
        QString dir = findLibDir("jna/" + lib->version().section('-', 0, 0));
        if (!dir.isEmpty())
            args << "-Djna.boot.library.path=" + dir;
        break;
    }
    return args;
}

}  // namespace zandex
