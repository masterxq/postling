// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

// The runs lull gives the service, with a mail server that is there, away,
// silent or refuses: lull always gets an answer in time, and nothing the user
// started is cut off. lull, KOnlineAccounts,
// NetworkManager and the server are stand-ins; needs a session bus of its own.

#include "accounts.h"
#include "backoff.h"
#include "engine.h"
#include "idlewatch.h"
#include "service.h"
#include "store.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QElapsedTimer>
#include <QPointer>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <csignal>
#include <functional>
#include <memory>

using namespace Postling;

namespace
{
constexpr int Budget = 7000;
const QString LullService = QStringLiteral("io.github.masterxq.Lull1");
const QString LullPath = QStringLiteral("/io/github/masterxq/Lull1");
const QString LullRegistration = QStringLiteral("/io/github/masterxq/Lull1/registration/1");
}

// An IMAP server with two empty folders.
class FakeImap : public QObject
{
    Q_OBJECT

public:
    enum Mode {
        Works,
        Silent, // takes the connection and says nothing
        SilentLogin, // greets, but does not answer the login
        SilentLater, // answers up to the login
        Refuses, // does not take the password
        RefusesFolder, // does not open its folders
    };
    Mode mode = Works;
    int connections = 0;
    int selects = 0;
    int appends = 0;
    // Takes messages, but does not say so.
    bool holdAppend = false;
    bool canIdle = true;
    int loginDelay = 0;

    bool start(quint16 port = 0)
    {
        connect(&m_server, &QTcpServer::newConnection, this, &FakeImap::accept, Qt::UniqueConnection);
        return m_server.listen(QHostAddress::LocalHost, port);
    }
    // Nobody listens on the port any more.
    void stop()
    {
        m_server.close();
        drop();
    }
    void drop()
    {
        const auto sockets = findChildren<QTcpSocket *>();
        for (QTcpSocket *socket : sockets) {
            socket->abort();
        }
    }
    quint16 port() const
    {
        return m_server.serverPort();
    }

    void finishAppend()
    {
        if (m_appending) {
            m_appending->write(m_appendTag + " OK done\r\n");
        }
    }

private:
    void accept()
    {
        while (QTcpSocket *socket = m_server.nextPendingConnection()) {
            ++connections;
            socket->setParent(this);
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                while (m_literal > 0 ? socket->bytesAvailable() > 0 : socket->canReadLine()) {
                    if (m_literal > 0) {
                        m_literal -= socket->read(m_literal).size();
                        if (m_literal == 0) {
                            ++appends;
                            m_appending = socket;
                            if (!holdAppend) {
                                finishAppend();
                            }
                        }
                        continue;
                    }
                    const QByteArray line = socket->readLine().trimmed();
                    if (!line.isEmpty()) { // the end of a message
                        answer(socket, line);
                    }
                }
            });
            if (mode != Silent) {
                socket->write("* OK ready\r\n");
            }
        }
    }
    void answer(QTcpSocket *socket, const QByteArray &line)
    {
        if (line == "DONE") {
            socket->write(m_idleTag + " OK done\r\n");
            return;
        }
        const QByteArray tag = line.left(line.indexOf(' '));
        const QByteArray command = line.mid(tag.size() + 1).split(' ').first().toUpper();
        const bool login = command == "LOGIN" || command == "AUTHENTICATE";
        if ((mode == SilentLogin && login) || (mode == SilentLater && !login)) {
            return;
        }
        if (login && mode == Refuses) {
            socket->write(tag + " NO wrong password\r\n");
            return;
        }
        if (mode == RefusesFolder && (command == "SELECT" || command == "EXAMINE")) {
            socket->write(tag + " NO broken\r\n");
            return;
        }
        if (login && loginDelay > 0) {
            QTimer::singleShot(loginDelay, socket, [socket, tag] {
                socket->write(tag + " OK done\r\n");
            });
            return;
        }
        if (command == "CAPABILITY") {
            socket->write(canIdle ? "* CAPABILITY IMAP4rev1 IDLE\r\n" : "* CAPABILITY IMAP4rev1\r\n");
        } else if (command == "LIST" || command == "LSUB") {
            socket->write("* " + command + " () \"/\" INBOX\r\n* " + command + " () \"/\" Drafts\r\n");
        } else if (command == "APPEND") {
            m_literal = line.mid(line.lastIndexOf('{') + 1).chopped(1).toLongLong();
            m_appendTag = tag;
            socket->write("+ go on\r\n");
            return;
        } else if (command == "SELECT" || command == "EXAMINE") {
            ++selects;
            socket->write("* FLAGS (\\Seen)\r\n* 0 EXISTS\r\n* 0 RECENT\r\n* OK [UIDVALIDITY 1] valid\r\n* OK [UIDNEXT 1] next\r\n");
        } else if (command == "LOGOUT") {
            socket->write("* BYE\r\n");
        } else if (command == "IDLE") {
            m_idleTag = tag;
            socket->write("+ idling\r\n");
            return;
        }
        socket->write(tag + " OK done\r\n");
    }

    QTcpServer m_server;
    QByteArray m_idleTag;
    QByteArray m_appendTag;
    QPointer<QTcpSocket> m_appending;
    qint64 m_literal = 0;
};

// A server for sending.
class FakeSmtp : public QObject
{
    Q_OBJECT

public:
    enum Mode {
        Works,
        Silent, // takes the connection and says nothing
        Holds, // takes the message, but does not say so
    };
    Mode mode = Works;
    int messages = 0;

    FakeSmtp()
    {
        connect(&m_server, &QTcpServer::newConnection, this, &FakeSmtp::accept);
        m_server.listen(QHostAddress::LocalHost);
    }
    quint16 port() const
    {
        return m_server.serverPort();
    }
    void taken()
    {
        if (m_last) {
            m_last->write("250 taken\r\n");
        }
    }

private:
    void accept()
    {
        while (QTcpSocket *socket = m_server.nextPendingConnection()) {
            socket->setParent(this);
            m_last = socket;
            m_data = false;
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                while (socket->canReadLine()) {
                    const QByteArray line = socket->readLine().trimmed();
                    if (m_data) {
                        if (line == ".") {
                            m_data = false;
                            ++messages;
                            if (mode == Works) {
                                taken();
                            }
                        }
                    } else if (line.startsWith("EHLO")) {
                        socket->write("250-here\r\n250 AUTH PLAIN\r\n");
                    } else if (line.startsWith("AUTH")) {
                        socket->write("235 welcome\r\n");
                    } else if (line == "DATA") {
                        m_data = true;
                        socket->write("354 go on\r\n");
                    } else {
                        socket->write("250 fine\r\n");
                    }
                }
            });
            if (mode != Silent) {
                socket->write("220 ready\r\n");
            }
        }
    }

    QTcpServer m_server;
    QPointer<QTcpSocket> m_last;
    bool m_data = false;
};

class FakeLull : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.masterxq.Lull1.Windows")

public:
    int registrations = 0;

public Q_SLOTS:
    Q_SCRIPTABLE QDBusObjectPath Register(const QVariantMap &)
    {
        ++registrations;
        return QDBusObjectPath(LullRegistration);
    }
};

class FakeRegistration : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.masterxq.Lull1.Registration")

public:
    QList<uint> done;

public Q_SLOTS:
    Q_SCRIPTABLE void Done(uint run, const QVariantMap &)
    {
        done.append(run);
    }
    Q_SCRIPTABLE void Unregister()
    {
    }

Q_SIGNALS:
    Q_SCRIPTABLE void Run(uint run, const QVariantMap &info);
};

class WindowTest : public QObject
{
    Q_OBJECT

private:
    // Everything the service uses, except the server.
    struct Daemon {
        QTemporaryDir dir;
        Store store;
        std::unique_ptr<Accounts> accounts;
        std::unique_ptr<Engine> engine;
        std::unique_ptr<Service> service;
        std::unique_ptr<IdleWatch> watch;
    };

    QDBusConnection m_other = QDBusConnection(QStringLiteral("none"));
    FakeLull m_lull;
    FakeRegistration m_registration;
    QProcess m_accountService;
    std::unique_ptr<FakeImap> m_imap;
    std::unique_ptr<FakeSmtp> m_smtp;
    std::unique_ptr<Daemon> m_daemon;
    uint m_run = 0;
    int m_network = 0;
    qint64 m_slept = 0;

    // Sends a run and waits for its answer; returns how long that took in
    // milliseconds, -1 if there was none within the budget.
    qint64 window(bool awake = false, uint network = 1, int budget = Budget)
    {
        const uint id = send(awake, network, budget);
        QElapsedTimer timer;
        timer.start();
        const bool answered = QTest::qWaitFor(
            [&] {
                return m_registration.done.contains(id);
            },
            budget);
        return answered ? timer.elapsed() : -1;
    }
    uint send(bool awake = false, uint network = 1, int budget = Budget)
    {
        const uint id = ++m_run;
        Q_EMIT m_registration.Run(id,
                                  {{QStringLiteral("reason"), QStringLiteral("window")},
                                   {QStringLiteral("budget-ms"), uint(budget)},
                                   {QStringLiteral("network"), network},
                                   {QStringLiteral("awake"), awake},
                                   {QStringLiteral("large"), true}});
        return id;
    }
    void changeNetwork()
    {
        QDBusMessage signal = QDBusMessage::createSignal(QStringLiteral("/org/freedesktop/NetworkManager"),
                                                         QStringLiteral("org.freedesktop.DBus.Properties"),
                                                         QStringLiteral("PropertiesChanged"));
        const QDBusObjectPath path(QStringLiteral("/org/freedesktop/NetworkManager/ActiveConnection/%1").arg(++m_network));
        signal << QStringLiteral("org.freedesktop.NetworkManager") << QVariantMap{{QStringLiteral("PrimaryConnection"), QVariant::fromValue(path)}} << QStringList();
        m_other.send(signal);
        QTest::qWait(200);
    }
    QVariantMap draft()
    {
        return {{QStringLiteral("account"), m_daemon->store.accounts().first().id},
                {QStringLiteral("to"), QStringLiteral("somebody@example.org")},
                {QStringLiteral("subject"), QStringLiteral("test")},
                {QStringLiteral("text"), QStringLiteral("test")}};
    }
    // Something the user did that could not go out at once.
    void queueForWindow(const std::function<qint64()> &what)
    {
        const quint16 port = m_imap->port();
        m_imap->stop();
        QVERIFY(what() > 0);
        QTRY_VERIFY(!m_daemon->engine->busy());
        QVERIFY(m_imap->start(port));
    }
    AccountState state()
    {
        return m_daemon->store.accounts().first().state;
    }

private Q_SLOTS:
    void initTestCase()
    {
#ifndef TUXLING
        QSKIP("built without lull");
#endif
        if (!QDBusConnection::sessionBus().isConnected() || qEnvironmentVariableIsEmpty("POSTLING_TEST_BUS")) {
            QSKIP("needs a session bus of its own (dbus-run-session)");
        }
        m_other = QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("others"));
        QVERIFY(m_other.registerObject(LullPath, &m_lull, QDBusConnection::ExportScriptableContents));
        QVERIFY(m_other.registerObject(LullRegistration, &m_registration, QDBusConnection::ExportScriptableContents));
        QVERIFY(m_other.registerService(LullService));
        QVERIFY(m_other.registerService(QStringLiteral("org.freedesktop.NetworkManager")));
    }

    void init()
    {
        cleanup(); // not called after an init() that failed
        m_imap = std::make_unique<FakeImap>();
        QVERIFY(m_imap->start());
        m_smtp = std::make_unique<FakeSmtp>();
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("POSTLING_PASSWORD"), QStringLiteral("secret"));
        m_accountService.setProcessEnvironment(env);
        m_accountService.setProcessChannelMode(QProcess::ForwardedChannels);
        m_accountService.start(QStringLiteral(FAKEACCOUNTS), {QStringLiteral("--imap-port"), QString::number(m_imap->port()), QStringLiteral("--smtp-port"), QString::number(m_smtp->port())});
        QVERIFY(m_accountService.waitForStarted());
        QTRY_VERIFY(QDBusConnection::sessionBus().interface()->isServiceRegistered(QStringLiteral("org.kde.KOnlineAccounts")));

        m_daemon = std::make_unique<Daemon>();
        QString error;
        QVERIFY2(m_daemon->store.open(m_daemon->dir.filePath(QStringLiteral("mail.db")), &error), qPrintable(error));
        const int before = m_lull.registrations;
        // NetworkManager is on the session bus here.
        const QDBusConnection bus = QDBusConnection::sessionBus();
        m_daemon->accounts = std::make_unique<Accounts>(m_daemon->store, bus);
        m_daemon->engine = std::make_unique<Engine>(m_daemon->store, *m_daemon->accounts, bus);
        m_daemon->engine->setSleptClock([this] {
            return m_slept;
        });
        m_daemon->service = std::make_unique<Service>(m_daemon->store, *m_daemon->accounts, *m_daemon->engine);
        // The account appears and is fetched for the first time.
        QTRY_COMPARE(m_daemon->store.accounts().size(), 1);
        QTRY_VERIFY(m_imap->selects > 0);
        QTRY_VERIFY(!m_daemon->engine->busy());
        QTRY_COMPARE(m_lull.registrations, before + 1);
        QTest::qWait(100);
        QCOMPARE(state(), AccountState::Ok);
    }

    void cleanup()
    {
        m_daemon.reset();
        if (m_accountService.state() != QProcess::NotRunning) {
            ::kill(pid_t(m_accountService.processId()), SIGCONT);
            m_accountService.kill();
            m_accountService.waitForFinished();
        }
        m_imap.reset();
        m_smtp.reset();
    }

    void backoff()
    {
        Backoff b;
        QVERIFY(b.due(1000));
        b.failed(1000);
        QVERIFY(b.due(1000));
        b.failed(1900);
        QVERIFY(!b.due(1900 + 900));
        QVERIFY(b.due(1900 + 1800 - 10));
        b.failed(3700);
        QVERIFY(!b.due(3700 + 1800));
        QVERIFY(b.due(3700 + 3600));
        for (int i = 0; i < 50; ++i) {
            b.failed(7300);
        }
        QVERIFY(b.due(7300 + 3600));
        b.reset();
        QVERIFY(b.due(7300));
    }

    void serverWorks()
    {
        const int selects = m_imap->selects;
        const qint64 ms = window();
        QVERIFY2(ms >= 0 && ms < 2000, qPrintable(QString::number(ms)));
        QVERIFY(m_imap->selects > selects);
    }

    void noNetwork()
    {
        const int connections = m_imap->connections;
        const qint64 ms = window(false, 0);
        QVERIFY(ms >= 0 && ms < 500);
        QCOMPARE(m_imap->connections, connections);
    }

    void serverAway_data()
    {
        QTest::addColumn<int>("mode"); // -1: nobody listens
        QTest::addColumn<int>("atMost");
        QTest::addColumn<int>("state");
        QTest::newRow("nobody listens") << -1 << 1000 << int(AccountState::Unreachable);
        QTest::newRow("silent") << int(FakeImap::Silent) << 5500 << int(AccountState::Unreachable);
        QTest::newRow("silent at the login") << int(FakeImap::SilentLogin) << 5500 << int(AccountState::Unreachable);
        QTest::newRow("silent after the login") << int(FakeImap::SilentLater) << 5500 << int(AccountState::Unreachable);
        QTest::newRow("wrong password") << int(FakeImap::Refuses) << 1000 << int(AccountState::LoginFailed);
    }
    void serverAway()
    {
        QFETCH(int, mode);
        QFETCH(int, atMost);
        QFETCH(int, state);
        const quint16 port = m_imap->port();
        if (mode < 0) {
            m_imap->stop();
        } else {
            m_imap->mode = FakeImap::Mode(mode);
        }
        for (int i = 0; i < 2; ++i) {
            const qint64 ms = window();
            QVERIFY2(ms >= 0 && ms <= atMost, qPrintable(QString::number(ms)));
            QCOMPARE(int(this->state()), state);
            QVERIFY(!m_daemon->engine->busy());
        }
        const int connections = m_imap->connections;
        m_imap->mode = FakeImap::Works;
        if (mode < 0) {
            QVERIFY(m_imap->start(port));
        }
        if (mode == FakeImap::Refuses) {
            // A password that is refused is left alone for a while, but not
            // with the display on.
            const qint64 ms = window();
            QVERIFY2(ms >= 0 && ms < 500, qPrintable(QString::number(ms)));
            QCOMPARE(m_imap->connections, connections);
            QVERIFY(window(true) >= 0);
        } else {
            // A server that is back is noticed in the next window.
            const qint64 ms = window();
            QVERIFY2(ms >= 0 && ms < 2000, qPrintable(QString::number(ms)));
            QCOMPARE(m_imap->connections, connections + 1);
        }
        QCOMPARE(this->state(), AccountState::Ok);
        const int selects = m_imap->selects;
        QVERIFY(window() >= 0);
        QVERIFY(m_imap->selects > selects);
    }

    // Also when the name server does not answer (postling-dev with --dns to a
    // silent address): the look-up
    // is part of the time the server has.
    void nameUnknown()
    {
        Server server;
        server.host = QStringLiteral("mail.nowhere.example");
        server.port = 143;
        server.socketType = QStringLiteral("Plain");
        server.userName = server.password = QStringLiteral("nobody");
        SyncPolicy policy;
        policy.answerMs = 5000;
        auto *run = new ImapRun(m_daemon->store, m_daemon->store.accounts().first().id, server, policy);
        QPointer<ImapRun> guard(run);
        QSignalSpy finished(run, &ImapRun::finished);
        QElapsedTimer timer;
        timer.start();
        run->start();
        QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty(), 5500);
        QCOMPARE(finished.first().first().value<AccountState>(), AccountState::Unreachable);
        QTRY_VERIFY(!guard);
        QVERIFY2(timer.elapsed() < 6000, qPrintable(QString::number(timer.elapsed())));
    }

    void networkChanges()
    {
        m_imap->mode = FakeImap::Refuses;
        QVERIFY(window() >= 0);
        QVERIFY(window() >= 0);
        m_imap->mode = FakeImap::Works;
        const int connections = m_imap->connections;
        QVERIFY(window() >= 0);
        QCOMPARE(m_imap->connections, connections);
        changeNetwork();
        QVERIFY(window() >= 0);
        QVERIFY(m_imap->connections > connections);
        QCOMPARE(state(), AccountState::Ok);
    }

    // The system fell asleep in a run: the next one gets its own answer.
    void nextRunWhileAtWork()
    {
        m_imap->mode = FakeImap::Silent;
        send();
        QTest::qWait(500);
        m_imap->mode = FakeImap::Works;
        const int selects = m_imap->selects;
        const qint64 ms = window();
        QVERIFY2(ms >= 0 && ms < 2000, qPrintable(QString::number(ms)));
        QVERIFY(m_imap->selects > selects);
        QCOMPARE(state(), AccountState::Ok);
    }

    // Work without a limit from before the sleep does not block the windows.
    void leftOverWork()
    {
        m_imap->mode = FakeImap::Silent;
        m_daemon->engine->syncAll(Engine::Why::User);
        QTest::qWait(500);
        QVERIFY(m_daemon->engine->busy());
        m_imap->mode = FakeImap::Works;
        m_slept += 60000;
        const int selects = m_imap->selects;
        const qint64 ms = window();
        QVERIFY2(ms >= 0 && ms < 2000, qPrintable(QString::number(ms)));
        QVERIFY(m_imap->selects > selects);
    }

    // The display went off, but the system did not sleep: what the user
    // started goes on, and the window does not wait for it.
    void workGoesOnWithDisplayOff()
    {
        m_imap->mode = FakeImap::SilentLater;
        m_daemon->engine->syncAll(Engine::Why::User);
        QTest::qWait(500);
        QVERIFY(m_daemon->engine->busy());
        const int connections = m_imap->connections;
        const qint64 ms = window();
        QVERIFY2(ms >= 0 && ms < 500, qPrintable(QString::number(ms)));
        QVERIFY(m_daemon->engine->busy());
        QCOMPARE(m_imap->connections, connections);
    }

    // The time of a window ends: only what it began itself ends with it.
    void windowEndsNextToOtherWork()
    {
        m_imap->mode = FakeImap::SilentLater;
        m_daemon->engine->syncAll(Engine::Why::User);
        QTest::qWait(500);
        QVERIFY(m_daemon->engine->busy());
        m_daemon->engine->abort();
        QVERIFY(m_daemon->engine->busy());
    }

    // The time of a window ends while the server takes a message: it is not
    // uploaded twice.
    void uploadIsNotCut()
    {
        queueForWindow([this] {
            return m_daemon->engine->saveDraft(draft());
        });
        m_imap->holdAppend = true;
        const qint64 ms = window(false, 1, 2000);
        QVERIFY2(ms >= 0, "not answered");
        QCOMPARE(m_imap->appends, 1);
        QVERIFY(m_daemon->engine->busy());
        m_imap->holdAppend = false;
        m_imap->finishAppend();
        QTRY_VERIFY(!m_daemon->engine->busy());
        QVERIFY(window() >= 0);
        QCOMPARE(m_imap->appends, 1);
    }

    // The user sends something while a window is at work that ends early.
    void userActsInWindow()
    {
        m_imap->mode = FakeImap::SilentLater;
        const uint id = send(false, 1, 15000);
        QTest::qWait(1000);
        QVERIFY(m_daemon->engine->send(draft()) > 0);
        m_imap->mode = FakeImap::Works;
        QTRY_VERIFY_WITH_TIMEOUT(m_registration.done.contains(id), 6000);
        QTRY_COMPARE(m_smtp->messages, 1);
    }

    // The display is on again after a sleep, and a message was on its way.
    void sendingBeforeSleepAndDisplayOn()
    {
        m_smtp->mode = FakeSmtp::Holds;
        QVERIFY(m_daemon->engine->send(draft()) > 0);
        QTRY_COMPARE(m_smtp->messages, 1);
        m_slept += 60000;
        m_daemon->engine->reached(m_daemon->store.accounts().first().id);
        m_smtp->mode = FakeSmtp::Works;
        QTRY_COMPARE_WITH_TIMEOUT(m_smtp->messages, 2, 6500);
        QTRY_VERIFY(!m_daemon->engine->busy());
        QCOMPARE(state(), AccountState::Ok);
    }

    // The same for a message that is being sent.
    void sendingIsNotCut()
    {
        queueForWindow([this] {
            return m_daemon->engine->send(draft());
        });
        m_smtp->mode = FakeSmtp::Holds;
        const qint64 ms = window(false, 1, 2000);
        QVERIFY2(ms >= 0, "not answered");
        QCOMPARE(m_smtp->messages, 1);
        QVERIFY(m_daemon->engine->busy());
        m_smtp->taken();
        QTRY_VERIFY(!m_daemon->engine->busy());
        QVERIFY(window() >= 0);
        QCOMPARE(m_smtp->messages, 1);
    }

    // The connection for receiving ends while the message goes out: it is not
    // sent again.
    void connectionLostWhileSending()
    {
        m_smtp->mode = FakeSmtp::Holds;
        QVERIFY(m_daemon->engine->send(draft()) > 0);
        QTRY_COMPARE(m_smtp->messages, 1);
        m_imap->drop();
        QTest::qWait(300);
        m_smtp->taken();
        QTRY_VERIFY(!m_daemon->engine->busy());
        m_smtp->mode = FakeSmtp::Works;
        QVERIFY(window() >= 0);
        QCOMPARE(m_smtp->messages, 1);
        QCOMPARE(state(), AccountState::Ok);
    }

    // The server for sending is silent: it has as long as any other, and new
    // mail is fetched all the same.
    void sendingServerSilent()
    {
        queueForWindow([this] {
            return m_daemon->engine->send(draft());
        });
        m_smtp->mode = FakeSmtp::Silent;
        const int selects = m_imap->selects;
        const qint64 ms = window(false, 1, 15000);
        QVERIFY2(ms >= 0 && ms < 6000, qPrintable(QString::number(ms)));
        QVERIFY(!m_daemon->engine->busy());
        QVERIFY(m_imap->selects > selects);
        m_smtp->mode = FakeSmtp::Works;
        QVERIFY(window() >= 0);
        QCOMPARE(m_smtp->messages, 1);
    }

    // The system slept while the server had the message, and its answer is
    // lost: the account does not wait for it for ever.
    void sendingBeforeSleep()
    {
        m_smtp->mode = FakeSmtp::Holds;
        QVERIFY(m_daemon->engine->send(draft()) > 0);
        QTRY_COMPARE(m_smtp->messages, 1);
        m_slept += 60000;
        const qint64 ms = window(false, 1, 15000);
        QVERIFY2(ms >= 0 && ms < 5500, qPrintable(QString::number(ms)));
        QVERIFY(!m_daemon->engine->busy());
        const int selects = m_imap->selects;
        m_smtp->mode = FakeSmtp::Works;
        QVERIFY(window() >= 0);
        QVERIFY(m_imap->selects > selects);
        QCOMPARE(state(), AccountState::Ok);
    }

    // A server that cannot tell about changes, and a folder that cannot be
    // opened: the two do not keep each other going.
    void noIdleAndBrokenFolder()
    {
        m_imap->canIdle = false;
        m_imap->mode = FakeImap::RefusesFolder;
        m_daemon->watch = std::make_unique<IdleWatch>(m_daemon->store, *m_daemon->accounts, QDBusConnection::sessionBus(), QDBusConnection::sessionBus());
        QObject::connect(m_daemon->watch.get(), &IdleWatch::reached, m_daemon->engine.get(), &Engine::reached);
        QObject::connect(m_daemon->watch.get(), &IdleWatch::changed, m_daemon->engine.get(), &Engine::hint);
        QObject::connect(m_daemon->engine.get(), &Engine::foldersChanged, m_daemon->watch.get(), &IdleWatch::update);
        m_imap->loginDelay = 50;
        m_daemon->engine->syncAll(Engine::Why::User);
        QTest::qWait(2000);
        QVERIFY(!m_daemon->engine->busy());
        const int connections = m_imap->connections;
        QTest::qWait(1500);
        QCOMPARE(m_imap->connections, connections);
    }

    // After a sleep nobody waits for the answer to an upload any more.
    void uploadBeforeSleep()
    {
        m_imap->holdAppend = true;
        QVERIFY(m_daemon->engine->saveDraft(draft()) > 0);
        QTRY_COMPARE(m_imap->appends, 1);
        m_imap->holdAppend = false;
        m_slept += 60000;
        const qint64 ms = window();
        QVERIFY2(ms >= 0 && ms < 2000, qPrintable(QString::number(ms)));
        QVERIFY(!m_daemon->engine->busy());
        QCOMPARE(m_imap->appends, 2);
    }

    // The run is given up while it waits for the password for sending.
    void passwordForSendingComesLate()
    {
        // The engine itself does not get to the message.
        QVERIFY(::kill(pid_t(m_accountService.processId()), SIGSTOP) == 0);
        QVERIFY(m_daemon->engine->send(draft()) > 0);
        Server server;
        server.host = QStringLiteral("127.0.0.1");
        server.port = m_imap->port();
        server.socketType = QStringLiteral("Plain");
        server.userName = server.password = QStringLiteral("nobody");
        auto *run = new ImapRun(m_daemon->store, m_daemon->store.accounts().first().id, server, SyncPolicy());
        QPointer<ImapRun> guard(run);
        ImapRun::SmtpAnswer answer;
        run->setSmtpProvider([&answer](ImapRun::SmtpAnswer a) {
            answer = std::move(a);
        });
        run->start();
        QTRY_VERIFY(answer);
        run->abort();
        QTRY_VERIFY(!guard);
        answer(true, server, QString());
        QTest::qWait(200);
        QVERIFY(::kill(pid_t(m_accountService.processId()), SIGCONT) == 0);
    }

    void accountServiceHangs()
    {
        QVERIFY(::kill(pid_t(m_accountService.processId()), SIGSTOP) == 0);
        const int connections = m_imap->connections;
        for (int i = 0; i < 2; ++i) {
            const qint64 ms = window(false, 1, 3000);
            QVERIFY2(ms >= 0 && ms < 2900, qPrintable(QString::number(ms)));
        }
        // The late answer starts nothing.
        QVERIFY(::kill(pid_t(m_accountService.processId()), SIGCONT) == 0);
        QTRY_VERIFY(!m_daemon->engine->busy());
        QCOMPARE(m_imap->connections, connections);
        QVERIFY(window() >= 0);
        QCOMPARE(state(), AccountState::Ok);
    }

    // Waiting for changes (IDLE): it gets through where the runs did not, and
    // starts over in another network.
    void waitingForChanges()
    {
        const quint16 port = m_imap->port();
        m_imap->stop();
        QVERIFY(window() >= 0);
        QCOMPARE(state(), AccountState::Unreachable);
        QVERIFY(m_imap->start(port));

        // Without a power manager on the bus it waits right away.
        m_daemon->watch = std::make_unique<IdleWatch>(m_daemon->store, *m_daemon->accounts, QDBusConnection::sessionBus(), QDBusConnection::sessionBus());
        QObject::connect(m_daemon->watch.get(), &IdleWatch::reached, m_daemon->engine.get(), &Engine::reached);
        QObject::connect(m_daemon->engine.get(), &Engine::networkChanged, m_daemon->watch.get(), &IdleWatch::networkChanged);
        QTRY_COMPARE(state(), AccountState::Ok);
        QTRY_VERIFY(!m_daemon->engine->busy());
        QTest::qWait(500);
        const int connections = m_imap->connections;
        changeNetwork();
        QTRY_COMPARE(m_imap->connections, connections + 1);
        // Nothing to catch up on this time.
        QTest::qWait(1000);
        QCOMPARE(m_imap->connections, connections + 1);
    }
};

QTEST_GUILESS_MAIN(WindowTest)

#include "windowtest.moc"
