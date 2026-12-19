// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "settings.h"

#include <KConfigGroup>
#include <KSharedConfig>

namespace Postling
{

static KConfigGroup group()
{
    return KSharedConfig::openConfig(QStringLiteral("postlingrc"), KConfig::SimpleConfig)->group(QStringLiteral("Sync"));
}

Settings Settings::read()
{
    KConfigGroup g = group();
    g.config()->reparseConfiguration();
    Settings s;
    s.textDays = g.readEntry("TextDays", s.textDays);
    s.maxTextKiB = g.readEntry("MaxTextKiB", s.maxTextKiB);
    s.saveOnMetered = g.readEntry("SaveOnMetered", s.saveOnMetered);
    s.cacheMiB = g.readEntry("CacheMiB", s.cacheMiB);
    return s;
}

void Settings::write() const
{
    KConfigGroup g = group();
    g.writeEntry("TextDays", textDays);
    g.writeEntry("MaxTextKiB", maxTextKiB);
    g.writeEntry("SaveOnMetered", saveOnMetered);
    g.writeEntry("CacheMiB", cacheMiB);
    g.sync();
}

}
