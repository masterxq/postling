// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QFile>
#include <QMap>
#include <QProcess>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>

#include <memory>
#include <unistd.h>

/*
 * The Dovecot of mailserver.py: one account anna@example.org / geheim1 with
 * the fixed set of messages, on 127.0.0.1 without TLS, in a directory of its
 * own. Every start writes a fresh set of messages.
 */
class MailServer
{
public:
    static constexpr const char *User = "anna@example.org";
    static constexpr const char *Password = "geheim1";

    ~MailServer()
    {
        stop();
    }

    // Why the server cannot run here, empty if it can.
    static QString skipReason()
    {
        if (geteuid() != 0) {
            return QStringLiteral("the test server (Dovecot) needs root");
        }
        if (QStandardPaths::findExecutable(QStringLiteral("dovecot")).isEmpty() || QStandardPaths::findExecutable(QStringLiteral("doveadm")).isEmpty()) {
            return QStringLiteral("dovecot is not installed");
        }
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty()) {
            return QStringLiteral("python3 is not installed");
        }
        if (!QFile::exists(QStringLiteral(MAILSERVER_SCRIPT))) {
            return QStringLiteral("mailserver.py not found");
        }
        return QString();
    }

    // A port on 127.0.0.1 nobody listens on, from `from` upwards.
    static int freePort(int from)
    {
        for (int port = from; port < from + 200; ++port) {
            QTcpServer probe;
            if (probe.listen(QHostAddress::LocalHost, quint16(port))) {
                return port;
            }
        }
        return 0;
    }

    bool start(const QStringList &extra = {}, QString *error = nullptr)
    {
        stop();
        auto failed = [this, error](const QString &why) {
            if (error) {
                *error = why + QLatin1Char('\n') + QString::fromLocal8Bit(m_process ? m_process->readAll() : QByteArray());
            }
            stop();
            return false;
        };
        m_dir = std::make_unique<QTemporaryDir>();
        if (!m_dir->isValid()) {
            return failed(QStringLiteral("no temporary directory"));
        }
        // Dovecot's processes run as the user mail and must reach the Maildir.
        QFile::setPermissions(m_dir->path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther
                                  | QFile::ExeOther);
        m_port = freePort(11143);
        if (!m_port) {
            return failed(QStringLiteral("no free port"));
        }
        m_process = std::make_unique<QProcess>();
        m_process->setProcessChannelMode(QProcess::MergedChannels);
        m_process->start(QStringLiteral("python3"),
                         QStringList{QStringLiteral(MAILSERVER_SCRIPT), m_dir->path(), QStringLiteral("--port"), QString::number(m_port)} + extra);
        if (!m_process->waitForStarted(5000)) {
            return failed(QStringLiteral("cannot start mailserver.py"));
        }
        // Ready when the greeting arrives.
        QDeadlineTimer deadline(15000);
        while (!deadline.hasExpired()) {
            if (m_process->state() != QProcess::Running) {
                return failed(QStringLiteral("mailserver.py ended"));
            }
            QTcpSocket socket;
            socket.connectToHost(QHostAddress::LocalHost, quint16(m_port));
            if (socket.waitForConnected(500) && socket.waitForReadyRead(2000) && socket.readAll().startsWith("* OK")) {
                return true;
            }
            QThread::msleep(100);
        }
        return failed(QStringLiteral("no greeting on port %1").arg(m_port));
    }

    void stop()
    {
        if (m_process) {
            if (m_process->state() != QProcess::NotRunning) {
                m_process->terminate();
                if (!m_process->waitForFinished(5000)) {
                    m_process->kill();
                    m_process->waitForFinished(2000);
                }
            }
            m_process.reset();
        }
        m_dir.reset();
    }

    int port() const
    {
        return m_port;
    }

    QString log() const
    {
        if (!m_dir) {
            return QString();
        }
        QFile f(m_dir->filePath(QStringLiteral("dovecot.log")));
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    }

    // doveadm of this server; ok tells whether it succeeded.
    QString doveadm(const QStringList &args, const QByteArray &input = {}, bool *ok = nullptr) const
    {
        QProcess p;
        p.start(QStringLiteral("doveadm"), QStringList{QStringLiteral("-c"), m_dir->filePath(QStringLiteral("dovecot.conf"))} + args);
        p.waitForStarted(5000);
        if (!input.isEmpty()) {
            p.write(input);
        }
        p.closeWriteChannel();
        const bool done = p.waitForFinished(20000);
        if (ok) {
            *ok = done && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
        }
        if (!done || p.exitCode() != 0) {
            qWarning() << "doveadm" << args << "failed:" << p.readAllStandardError();
        }
        return QString::fromUtf8(p.readAllStandardOutput());
    }

    // UID -> flags of the messages of a mailbox, without \Recent.
    QMap<qint64, QStringList> messages(const QString &mailbox) const
    {
        QMap<qint64, QStringList> result;
        const QString out = doveadm({QStringLiteral("-f"), QStringLiteral("tab"), QStringLiteral("fetch"), QStringLiteral("-u"), QLatin1String(User),
                                     QStringLiteral("uid flags"), QStringLiteral("mailbox"), mailbox, QStringLiteral("all")});
        const QStringList lines = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (int i = 1; i < lines.size(); ++i) {
            const QStringList cols = lines.at(i).split(QLatin1Char('\t'));
            QStringList flags = cols.value(1).split(QLatin1Char(' '), Qt::SkipEmptyParts);
            flags.removeAll(QStringLiteral("\\Recent"));
            flags.sort();
            result.insert(cols.at(0).toLongLong(), flags);
        }
        return result;
    }

    QList<qint64> uids(const QString &mailbox) const
    {
        return messages(mailbox).keys();
    }

    // UID of the message with this Message-ID (without < >), 0 if none.
    qint64 uidOf(const QString &mailbox, const QString &messageId) const
    {
        const QString out = doveadm({QStringLiteral("-f"), QStringLiteral("tab"), QStringLiteral("fetch"), QStringLiteral("-u"), QLatin1String(User),
                                     QStringLiteral("uid"), QStringLiteral("mailbox"), mailbox, QStringLiteral("header"), QStringLiteral("Message-ID"),
                                     QLatin1Char('<') + messageId + QLatin1Char('>')});
        const QStringList lines = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        return lines.size() == 2 ? lines.at(1).toLongLong() : 0;
    }

    bool save(const QString &mailbox, const QByteArray &raw) const
    {
        bool ok = false;
        doveadm({QStringLiteral("save"), QStringLiteral("-u"), QLatin1String(User), QStringLiteral("-m"), mailbox}, raw, &ok);
        return ok;
    }

    bool expunge(const QString &mailbox, qint64 uid) const
    {
        bool ok = false;
        doveadm({QStringLiteral("expunge"), QStringLiteral("-u"), QLatin1String(User), QStringLiteral("mailbox"), mailbox, QStringLiteral("uid"), QString::number(uid)},
                {}, &ok);
        return ok;
    }

    bool setFlag(bool add, const QString &flag, const QString &mailbox, qint64 uid) const
    {
        bool ok = false;
        doveadm({QStringLiteral("flags"), add ? QStringLiteral("add") : QStringLiteral("remove"), QStringLiteral("-u"), QLatin1String(User), flag,
                 QStringLiteral("mailbox"), mailbox, QStringLiteral("uid"), QString::number(uid)},
                {}, &ok);
        return ok;
    }

    bool setUidValidity(const QString &mailbox, qint64 value) const
    {
        bool ok = false;
        doveadm({QStringLiteral("mailbox"), QStringLiteral("update"), QStringLiteral("-u"), QLatin1String(User), QStringLiteral("--uid-validity"), QString::number(value),
                 mailbox},
                {}, &ok);
        return ok;
    }

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<QProcess> m_process;
    int m_port = 0;
};

/*
 * The SMTP server of smtpsink.py: accepts the login of anna@example.org and
 * keeps every message as <n>.eml with its envelope in <n>.env.
 */
class SmtpSink
{
public:
    ~SmtpSink()
    {
        stop();
    }

    bool start(const QStringList &extra = {})
    {
        stop();
        m_dir = std::make_unique<QTemporaryDir>();
        m_port = MailServer::freePort(11025);
        m_process = std::make_unique<QProcess>();
        m_process->setProcessChannelMode(QProcess::ForwardedChannels);
        m_process->start(QStringLiteral("python3"),
                         QStringList{QStringLiteral(SMTPSINK_SCRIPT), m_dir->path(), QStringLiteral("--port"), QString::number(m_port)} + extra);
        if (!m_process->waitForStarted(5000)) {
            return false;
        }
        QDeadlineTimer deadline(10000);
        while (!deadline.hasExpired() && m_process->state() == QProcess::Running) {
            QTcpSocket socket;
            socket.connectToHost(QHostAddress::LocalHost, quint16(m_port));
            if (socket.waitForConnected(500) && socket.waitForReadyRead(2000) && socket.readAll().startsWith("220")) {
                return true;
            }
            QThread::msleep(100);
        }
        return false;
    }

    void stop()
    {
        if (m_process) {
            m_process->kill();
            m_process->waitForFinished(2000);
            m_process.reset();
        }
        m_dir.reset();
    }

    int port() const
    {
        return m_port;
    }

    // The messages received so far, oldest first.
    QList<QByteArray> messages() const
    {
        return files(QStringLiteral("eml"));
    }

    // Their envelopes: "from <a>\nto <b>\n..."
    QList<QByteArray> envelopes() const
    {
        return files(QStringLiteral("env"));
    }

private:
    QList<QByteArray> files(const QString &suffix) const
    {
        QList<QByteArray> result;
        for (int n = 1;; ++n) {
            QFile f(m_dir->filePath(QStringLiteral("%1.%2").arg(n).arg(suffix)));
            if (!f.open(QIODevice::ReadOnly)) {
                return result;
            }
            result.append(f.readAll());
        }
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<QProcess> m_process;
    int m_port = 0;
};
