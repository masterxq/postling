// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "idlewatch.h"
#include "accounts.h"
#ifdef LINAUTO
#include "carapp.h"
#endif
#include "engine.h"
#include "schema.h"
#include "notifier.h"
#include "service.h"

#include <KLocalizedString>
#include "store.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDBusConnection>

#include <cstdio>

using namespace Postling;

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("postlingd"));
    app.setApplicationVersion(QStringLiteral(POSTLING_VERSION));
    // Every KJob holds an event loop locker: when the last job of a run is
    // gone, the application would quit.
    app.setQuitLockEnabled(false);
    KLocalizedString::setApplicationDomain("postling");

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Mail service of Postling"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.process(app);

    if (!QDBusConnection::sessionBus().isConnected()) {
        std::fprintf(stderr, "postlingd: no session bus\n");
        return 1;
    }

    Store store;
    QString error;
    if (!store.open(databasePath(), &error)) {
        std::fprintf(stderr, "postlingd: cannot open %s: %s\n", qPrintable(databasePath()), qPrintable(error));
        return 1;
    }

    Accounts accounts(store, QDBusConnection::sessionBus());
    Engine engine(store, accounts, QDBusConnection::systemBus());
    Notifier notifier(store, engine);
    Service service(store, accounts, engine);
    IdleWatch watch(store, accounts, QDBusConnection::sessionBus(), QDBusConnection::systemBus());
    QObject::connect(&watch, &IdleWatch::changed, &engine, &Engine::hint);
    QObject::connect(&watch, &IdleWatch::reached, &engine, &Engine::reached);
    QObject::connect(&engine, &Engine::networkChanged, &watch, &IdleWatch::networkChanged);
    QObject::connect(&engine, &Engine::foldersChanged, &watch, &IdleWatch::update);
    if (!service.start()) {
        return 1;
    }
#ifdef LINAUTO
    // The inboxes for a car display; called only while a car is connected.
    CarApp car(store, engine);
    if (!car.start()) {
        std::fprintf(stderr, "postlingd: the bus name for the car is taken\n");
    }
#endif
    return app.exec();
}
