// Copyright (C) 2026 Unlicensed Engineers. SPDX-License-Identifier: GPL-2.0-only

#include "qzandex.h"

#include <qpa/qplatformintegrationplugin.h>

QT_BEGIN_NAMESPACE

class QZandexIntegrationPlugin : public QPlatformIntegrationPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformIntegrationFactoryInterface_iid FILE "zandex.json")
public:
    QPlatformIntegration *create(const QString &system, const QStringList &paramList) override
    {
        Q_UNUSED(paramList);
        if (!system.compare(QLatin1String("zandex"), Qt::CaseInsensitive))
            return new QZandexIntegration;
        return nullptr;
    }
};

QT_END_NAMESPACE

#include "main.moc"
