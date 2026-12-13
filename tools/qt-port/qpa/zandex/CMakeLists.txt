# Copyright (C) 2026 Unlicensed Engineers. SPDX-License-Identifier: GPL-2.0-only
#
# Qt's platform plugin for Zandex. tools/build-qt.sh copies this directory to
# qtbase's src/plugins/platforms/zandex and adds it to that CMakeLists.txt.

qt_internal_add_plugin(QZandexIntegrationPlugin
    OUTPUT_NAME qzandex
    PLUGIN_TYPE platforms
    DEFAULT_IF "zandex" IN_LIST QT_QPA_PLATFORMS
    SOURCES
        main.cpp
        qzandex.h
        qzandexintegration.cpp
        qzandexwindow.cpp
    LIBRARIES
        Qt::Core
        Qt::CorePrivate
        Qt::Gui
        Qt::GuiPrivate
        EGL::EGL
)
