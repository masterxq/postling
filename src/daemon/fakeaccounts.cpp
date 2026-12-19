// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

/*
 * For development and tests: stands in for KOnlineAccounts on the session
 * bus with one mail account, so that the service and the application run
 * against a test server without the system's accounts.
 *
 * postling-fakeaccounts --host 127.0.0.1 --imap-port 11143 --smtp-port 11025 --user anna@example.org
 * The password is read from POSTLING_PASSWORD.
 */

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QDBusUnixFileDescriptor>

#include <cstdio>
#include <unistd.h>

struct Setup {
    QString host;
    int imapPort = 0;
    int smtpPort = 0;
    QString socket;
    QString user;
    QByteArray password;
};
static Setup s_setup;

static QDBusUnixFileDescriptor passwordPipe()
{
    int fds[2];
    if (pipe(fds) != 0) {
        return {};
    }
    (void)!write(fds[1], s_setup.password.constData(), size_t(s_setup.password.size()));
    close(fds[1]);
    QDBusUnixFileDescriptor fd(fds[0]);
    close(fds[0]);
    return fd;
}

class Manager : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.KOnlineAccounts.Manager")
    Q_PROPERTY(QList<QDBusObjectPath> accounts READ accounts)

public:
    explicit Manager(QObject *parent)
        : QDBusAbstractAdaptor(parent)
    {
    }
    QList<QDBusObjectPath> accounts() const
    {
        return {QDBusObjectPath(QStringLiteral("/org/kde/KOnlineAccounts/Accounts/test1"))};
    }

public Q_SLOTS:
    void registerApp(const QString &)
    {
    }
    void requestAccount(const QStringList &, const QString &)
    {
    }

Q_SIGNALS:
    void accountAccessGranted();
    void accountRemoved(const QDBusObjectPath &path);
    void accountChanged(const QDBusObjectPath &path);
};

class Account : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.KOnlineAccounts.Account")
    Q_PROPERTY(QStringList types READ types)
    Q_PROPERTY(QString displayName READ displayName)

public:
    explicit Account(QObject *parent)
        : QDBusAbstractAdaptor(parent)
    {
    }
    QStringList types() const
    {
        return {QStringLiteral("imap"), QStringLiteral("smtp")};
    }
    QString displayName() const
    {
        return s_setup.user;
    }
};

#define MAIL_PROPERTIES(Class, portMember) \
    Q_PROPERTY(QString hostname READ hostname) \
    Q_PROPERTY(int port READ port) \
    Q_PROPERTY(QString username READ username) \
    Q_PROPERTY(QString socketType READ socketType) \
    Q_PROPERTY(QString authenticationType READ authenticationType) \
public: \
    explicit Class(QObject *parent) \
        : QDBusAbstractAdaptor(parent) \
    { \
    } \
    QString hostname() const \
    { \
        return s_setup.host; \
    } \
    int port() const \
    { \
        return s_setup.portMember; \
    } \
    QString username() const \
    { \
        return s_setup.user; \
    } \
    QString socketType() const \
    { \
        return s_setup.socket; \
    } \
    QString authenticationType() const \
    { \
        return QStringLiteral("PasswordCleartext"); \
    } \
public Q_SLOTS: \
    QDBusUnixFileDescriptor password() \
    { \
        return passwordPipe(); \
    }

class Imap : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.KOnlineAccounts.IMAP")
    MAIL_PROPERTIES(Imap, imapPort)
};

class Smtp : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.KOnlineAccounts.SMTP")
    MAIL_PROPERTIES(Smtp, smtpPort)
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOptions({{QStringLiteral("host"), QStringLiteral("Mail server."), QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                       {QStringLiteral("imap-port"), QStringLiteral("IMAP port."), QStringLiteral("port"), QStringLiteral("11143")},
                       {QStringLiteral("smtp-port"), QStringLiteral("SMTP port."), QStringLiteral("port"), QStringLiteral("11025")},
                       {QStringLiteral("socket"), QStringLiteral("SSL, STARTTLS or Plain."), QStringLiteral("type"), QStringLiteral("Plain")},
                       {QStringLiteral("user"), QStringLiteral("User name and address."), QStringLiteral("user"), QStringLiteral("anna@example.org")}});
    parser.process(app);
    s_setup.host = parser.value(QStringLiteral("host"));
    s_setup.imapPort = parser.value(QStringLiteral("imap-port")).toInt();
    s_setup.smtpPort = parser.value(QStringLiteral("smtp-port")).toInt();
    s_setup.socket = parser.value(QStringLiteral("socket"));
    s_setup.user = parser.value(QStringLiteral("user"));
    s_setup.password = qgetenv("POSTLING_PASSWORD");

    QObject manager;
    new Manager(&manager);
    QObject account;
    new Account(&account);
    new Imap(&account);
    new Smtp(&account);
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.registerObject(QStringLiteral("/org/kde/KOnlineAccounts"), &manager)
        || !bus.registerObject(QStringLiteral("/org/kde/KOnlineAccounts/Accounts/test1"), &account)
        || !bus.registerService(QStringLiteral("org.kde.KOnlineAccounts"))) {
        std::fprintf(stderr, "postling-fakeaccounts: cannot take org.kde.KOnlineAccounts on the session bus\n");
        return 1;
    }
    return app.exec();
}

#include "fakeaccounts.moc"
