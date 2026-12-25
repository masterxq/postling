// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <linauto-car/linauto-car.h>

namespace Postling
{

class Engine;
class Store;

/*
 * The inboxes on a car display through linauto (org.linauto.CarApp1): the
 * newest messages of all inboxes or of one account and a message to read.
 * The car user interface draws the screens, remembers the chosen account and
 * applies the visibility settings of the phone; it calls only while a car is
 * connected.
 */
class CarApp : public Linauto::CarAppService
{
    Q_OBJECT

public:
    CarApp(Store &store, Engine &engine, QObject *parent = nullptr);
    // Requests the bus name the desktop entry of the application names.
    bool start();
    // Names to show for accounts, in their order: the domain of an address
    // while it tells them apart, else the part before it, else the address.
    // Others see the display too, so no more of an address than needed.
    static QStringList accountTitles(const QStringList &names);

protected:
    QVariantMap screen(const QString &path, const QVariantMap &context) override;
    QVariantMap activate(const QString &path, const QString &action, const QVariantMap &args) override;
    QString resolveConversation(const QString &conversationId) override;

private:
    // Of one account, 0: of all.
    QVariantMap inbox(qint64 account);
    QVariantMap message(qint64 id);
    // The row a message path names, 0 if it is none.
    static qint64 rowOf(const QString &path);

    Store &m_store;
    Engine &m_engine;
};

}
