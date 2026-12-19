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
 * newest messages of all inboxes and a message to read. The car user
 * interface draws the screens and applies the visibility settings of the
 * phone; it calls only while a car is connected.
 */
class CarApp : public Linauto::CarAppService
{
    Q_OBJECT

public:
    CarApp(Store &store, Engine &engine, QObject *parent = nullptr);
    // Requests the bus name the desktop entry of the application names.
    bool start();

protected:
    QVariantMap screen(const QString &path, const QVariantMap &context) override;
    QVariantMap activate(const QString &path, const QString &action, const QVariantMap &args) override;
    QString resolveConversation(const QString &conversationId) override;

private:
    QVariantMap inbox();
    QVariantMap message(qint64 id);
    // The row a message path names, 0 if it is none.
    static qint64 rowOf(const QString &path);

    Store &m_store;
    Engine &m_engine;
};

}
