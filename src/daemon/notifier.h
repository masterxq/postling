// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "engine.h"

#include <QHash>
#include <QObject>
#include <QPointer>

class KNotification;
namespace KPeople
{
class PersonsModel;
}

namespace Postling
{

/*
 * Tells the user about new messages of the folders that notify, and about
 * messages that could not be sent. A notification stays until the user
 * removes it or its message was read or went away. The settings
 * ([Notifications] of postlingrc): off, people in the contacts only, a quiet
 * time in which notifications come without sound.
 */
class Notifier : public QObject
{
    Q_OBJECT

public:
    Notifier(Store &store, Engine &engine, QObject *parent = nullptr);

private:
    void lookForNew();
    void withdrawRead();
    void show(const Store::Unnotified &message, bool quiet);
    void showSummary(qint64 folder, int count, bool quiet);
    void sendFailed(qint64 message, const QString &error);
    // Brings the application to the front, at a message, a folder or as it is.
    void openApplication(const QString &target, const QString &activationToken);
    bool isContact(const QString &address);
    static bool quietNow(int from, int to);

    Store &m_store;
    Engine &m_engine;
    // Notifications shown, by the row of their message.
    QHash<qint64, QPointer<KNotification>> m_shown;
    QPointer<KNotification> m_summary;
    KPeople::PersonsModel *m_people = nullptr;
    // What the user was told about messages that are not sent yet.
    QHash<qint64, QString> m_sendErrors;
};

}
