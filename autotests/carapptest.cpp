// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "accounts.h"
#include "carapp.h"
#include "engine.h"
#include "schema.h"
#include "store.h"

#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace Postling;

namespace
{
class OpenCarApp : public CarApp
{
public:
    using CarApp::CarApp;
    using CarApp::screen;
};

QVariantList list(const QVariant &v)
{
    return v.toList();
}
}

class CarAppTest : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    Store m_store;
    Accounts m_accounts{m_store, QDBusConnection(QStringLiteral("none"))};
    Engine m_engine{m_store, m_accounts, QDBusConnection(QStringLiteral("none"))};
    OpenCarApp m_car{m_store, m_engine};

    qint64 mail(const QString &address, int messages)
    {
        const qint64 account = m_store.addAccount(QStringLiteral("koa-") + address, address);
        Store::RemoteFolder inbox;
        inbox.path = QStringLiteral("INBOX");
        inbox.role = FolderRole::Inbox;
        if (!account || !m_store.reconcileFolders(account, {inbox})) {
            return 0;
        }
        const QList<Store::Folder> folders = m_store.folders(account);
        QList<Header> headers;
        for (int i = 0; i < messages; ++i) {
            Header h;
            h.uid = i + 1;
            h.subject = QStringLiteral("To %1").arg(address);
            h.senderName = QStringLiteral("Bea Example");
            h.date = 1700000000 + i;
            headers.append(h);
        }
        return m_store.addMessages(folders.first().id, headers) && m_store.updateCounts(folders.first().id) ? account : 0;
    }

    QVariantMap inbox(const QString &account)
    {
        return m_car.screen(QStringLiteral("/"), {{QStringLiteral("account"), account}});
    }

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QString error;
        QVERIFY2(m_store.open(m_dir.filePath(QStringLiteral("mail.db")), &error), qPrintable(error));
    }

    void titles()
    {
        const auto t = [](const QStringList &names) {
            return CarApp::accountTitles(names);
        };
        QCOMPARE(t({QStringLiteral("anna@example.org"), QStringLiteral("office@example.com")}),
                 QStringList({QStringLiteral("example.org"), QStringLiteral("example.com")}));
        // The same provider twice: the part before it.
        QCOMPARE(t({QStringLiteral("anna@example.org"), QStringLiteral("club@Example.org"), QStringLiteral("a@example.com")}),
                 QStringList({QStringLiteral("anna"), QStringLiteral("club"), QStringLiteral("example.com")}));
        // Neither tells them apart.
        QCOMPARE(t({QStringLiteral("a@x.org"), QStringLiteral("b@x.org"), QStringLiteral("a@y.org"), QStringLiteral("c@y.org")}),
                 QStringList({QStringLiteral("a@x.org"), QStringLiteral("b"), QStringLiteral("a@y.org"), QStringLiteral("c")}));
        QCOMPARE(t({QStringLiteral("Work"), QStringLiteral("anna@example.org")}), QStringList({QStringLiteral("Work"), QStringLiteral("example.org")}));
    }

    void accounts()
    {
        QVERIFY(mail(QStringLiteral("anna@example.org"), 2));
        // One account: nothing to choose.
        QVariantMap s = inbox({});
        QVERIFY(!s.contains(QStringLiteral("accounts")));
        QCOMPARE(list(s.value(QStringLiteral("rows"))).size(), 2);

        const qint64 second = mail(QStringLiteral("office@example.com"), 3);
        QVERIFY(second);
        s = inbox({});
        QVariantMap a = s.value(QStringLiteral("accounts")).toMap();
        QCOMPARE(a.value(QStringLiteral("current")).toString(), QString());
        const QVariantList entries = list(a.value(QStringLiteral("entries")));
        QCOMPARE(entries.size(), 3);
        QCOMPARE(entries.at(0).toMap().value(QStringLiteral("id")).toString(), QString());
        QCOMPARE(entries.at(0).toMap().value(QStringLiteral("count")).toUInt(), 5u);
        QCOMPARE(entries.at(2).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("example.com"));
        QCOMPARE(entries.at(2).toMap().value(QStringLiteral("count")).toUInt(), 3u);
        QCOMPARE(list(s.value(QStringLiteral("rows"))).size(), 5);

        const QString id = QString::number(second);
        s = inbox(id);
        a = s.value(QStringLiteral("accounts")).toMap();
        QCOMPARE(a.value(QStringLiteral("current")).toString(), id);
        QCOMPARE(list(s.value(QStringLiteral("rows"))).size(), 3);

        // An account that is gone: all of them.
        s = inbox(QStringLiteral("999"));
        QCOMPARE(s.value(QStringLiteral("accounts")).toMap().value(QStringLiteral("current")).toString(), QString());
        QCOMPARE(list(s.value(QStringLiteral("rows"))).size(), 5);
    }
};

QTEST_MAIN(CarAppTest)
#include "carapptest.moc"
