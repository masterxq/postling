// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QQuickWebEngineProfile>
#include <qqmlregistration.h>

namespace Postling
{
class RemoteFilter;

/*
 * What a web view needs to show a message as its sender designed it without
 * telling anybody: a profile that keeps nothing and lets no request to the
 * internet through unless the user allowed it for this message. Scripts are
 * switched off by the view.
 */
class MailView : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickWebEngineProfile *profile READ profile CONSTANT)
    // Requests to the internet (pictures, style sheets, fonts) are let through.
    Q_PROPERTY(bool allowRemote READ allowRemote WRITE setAllowRemote NOTIFY allowRemoteChanged)
    // The message wanted something from the internet and did not get it.
    Q_PROPERTY(bool blocked READ blocked NOTIFY blockedChanged)

public:
    explicit MailView(QObject *parent = nullptr);

    QQuickWebEngineProfile *profile() const
    {
        return m_profile;
    }
    bool allowRemote() const;
    void setAllowRemote(bool allow);
    bool blocked() const
    {
        return m_blocked;
    }
    // A new message is shown.
    Q_INVOKABLE void reset();

Q_SIGNALS:
    void allowRemoteChanged();
    void blockedChanged();

private:
    QQuickWebEngineProfile *m_profile;
    RemoteFilter *m_filter;
    bool m_blocked = false;
};

}
