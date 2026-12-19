// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "config.h"

#include <KConfigGroup>

#include <QCoreApplication>
#include <QJSEngine>

namespace Postling
{

static Config *s_config = nullptr;

Config::Config(QObject *parent)
    : QObject(parent)
    , m_config(KSharedConfig::openConfig(QStringLiteral("postlingrc"), KConfig::SimpleConfig))
{
}

Config *Config::instance()
{
    if (!s_config) {
        s_config = new Config(QCoreApplication::instance());
    }
    return s_config;
}

Config *Config::create(QQmlEngine *, QJSEngine *)
{
    Config *config = instance();
    QJSEngine::setObjectOwnership(config, QJSEngine::CppOwnership);
    return config;
}

QVariant Config::read(const QString &group, const QString &key, const QVariant &fallback) const
{
    return m_config->group(group).readEntry(key, fallback);
}

void Config::write(const QString &group, const QString &key, const QVariant &value)
{
    KConfigGroup g = m_config->group(group);
    if (g.readEntry(key, QVariant(value.metaType())) == value && g.hasKey(key)) {
        return;
    }
    g.writeEntry(key, value);
    m_config->sync();
    Q_EMIT changed();
}

QString Config::accountValue(const QString &account, const QString &key, const QString &fallback) const
{
    return m_config->group(QStringLiteral("Account ") + account).readEntry(key, fallback);
}

void Config::setAccountValue(const QString &account, const QString &key, const QString &value)
{
    KConfigGroup g = m_config->group(QStringLiteral("Account ") + account);
    if (g.readEntry(key, QString()) == value) {
        return;
    }
    g.writeEntry(key, value);
    m_config->sync();
    Q_EMIT changed();
}

}

#include "moc_config.cpp"
