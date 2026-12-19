// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

// Development tool: synchronises one IMAP account into a database and prints
// what is in it afterwards. The password comes from the environment
// (POSTLING_PASSWORD), never from the command line.

#include "imaprun.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>

#include <cstdio>

using namespace Postling;

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setQuitLockEnabled(false);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOptions({{QStringLiteral("db"), QStringLiteral("Database file."), QStringLiteral("file"), QStringLiteral("probe.db")},
                       {QStringLiteral("host"), QStringLiteral("IMAP server."), QStringLiteral("host")},
                       {QStringLiteral("port"), QStringLiteral("Port."), QStringLiteral("port"), QStringLiteral("993")},
                       {QStringLiteral("socket"), QStringLiteral("SSL, STARTTLS or Plain."), QStringLiteral("type"), QStringLiteral("SSL")},
                       {QStringLiteral("user"), QStringLiteral("User name."), QStringLiteral("user")},
                       {QStringLiteral("days"), QStringLiteral("Keep the text of this many days."), QStringLiteral("days"), QStringLiteral("90")},
                       {QStringLiteral("headers"), QStringLiteral("Headers per folder and run."), QStringLiteral("n"), QStringLiteral("2000")},
                       {QStringLiteral("op"), QStringLiteral("Queue first: seen, unseen, star, move, delete, body, part; then only the queue runs."), QStringLiteral("op")},
                       {QStringLiteral("where"), QStringLiteral("SQL condition naming the messages of --op."), QStringLiteral("sql")},
                       {QStringLiteral("target"), QStringLiteral("Path of the target folder of --op move."), QStringLiteral("path")},
                       {QStringLiteral("part"), QStringLiteral("Part id of --op part."), QStringLiteral("id")},
                       {QStringLiteral("list"), QStringLiteral("Print this many messages per folder."), QStringLiteral("n"), QStringLiteral("5")}});
    parser.process(app);

    Store store;
    QString error;
    if (!store.open(parser.value(QStringLiteral("db")), &error)) {
        std::fprintf(stderr, "cannot open database: %s\n", qPrintable(error));
        return 1;
    }
    const QString user = parser.value(QStringLiteral("user"));
    qint64 account = store.accountForKoaId(user);
    if (!account) {
        account = store.addAccount(user, user);
    }

    Server server;
    server.host = parser.value(QStringLiteral("host"));
    server.port = parser.value(QStringLiteral("port")).toInt();
    server.socketType = parser.value(QStringLiteral("socket"));
    server.userName = user;
    server.password = QString::fromUtf8(qgetenv("POSTLING_PASSWORD"));
    SyncPolicy policy;
    policy.bodySince = QDateTime::currentSecsSinceEpoch() - parser.value(QStringLiteral("days")).toLongLong() * 86400;
    policy.headersPerFolder = parser.value(QStringLiteral("headers")).toInt();

    const QString op = parser.value(QStringLiteral("op"));
    QList<qint64> rows;
    if (!op.isEmpty()) {
        policy.tasksOnly = true;
        const QByteArray sql = QByteArray("SELECT id FROM message WHERE ") + parser.value(QStringLiteral("where")).toUtf8();
        Statement q(store.database(), sql.constData());
        while (q.step() == Statement::Row) {
            rows.append(q.int64(0));
        }
        std::printf("%s: %lld messages\n", qPrintable(op), qint64(rows.size()));
        if (op == QLatin1String("seen")) {
            store.queueFlags(rows, Seen, 0, nullptr);
        } else if (op == QLatin1String("unseen")) {
            store.queueFlags(rows, 0, Seen, nullptr);
        } else if (op == QLatin1String("star")) {
            store.queueFlags(rows, Flagged, 0, nullptr);
        } else if (op == QLatin1String("move")) {
            qint64 target = 0;
            for (const Store::Folder &f : store.folders(account)) {
                if (f.path == parser.value(QStringLiteral("target"))) {
                    target = f.id;
                }
            }
            store.queueMove(rows, target, nullptr);
        } else if (op == QLatin1String("delete")) {
            store.queueExpunge(rows, nullptr);
        } else if (op == QLatin1String("body")) {
            for (qint64 row : std::as_const(rows)) {
                store.queueFetch(OperationKind::FetchBody, row, QString());
            }
        } else if (op == QLatin1String("part")) {
            for (qint64 row : std::as_const(rows)) {
                store.queueFetch(OperationKind::FetchPart, row, parser.value(QStringLiteral("part")));
            }
        }
    }

    QElapsedTimer timer;
    timer.start();
    int result = 0;
    auto *run = new ImapRun(store, account, server, policy);
    QObject::connect(run, &ImapRun::finished, &app, [&](AccountState state, const QString &message, bool complete) {
        std::printf("finished after %lld ms: state %d %s%s\n", timer.elapsed(), int(state), qPrintable(message), complete ? "" : " (more to fetch)");
        result = state == AccountState::Ok ? 0 : 2;
        const int list = parser.value(QStringLiteral("list")).toInt();
        for (const Store::Folder &f : store.folders(account)) {
            Statement count(store.database(), "SELECT total, unread, (SELECT COUNT(*) FROM message WHERE folder = ?1 AND body_state = 1) FROM folder WHERE id = ?1");
            count.bind(1, f.id);
            count.step();
            std::printf("%-30s role %d sync %d  total %lld unread %lld with text %lld backfill %lld\n", qPrintable(f.path), int(f.role), int(f.sync),
                        count.int64(0), count.int64(1), count.int64(2), f.backfill);
            Statement q(store.database(),
                        "SELECT uid, flags, attachments, thread, sender_name, sender_address, subject, preview FROM message WHERE folder = ?"
                        " ORDER BY date DESC LIMIT ?");
            q.bind(1, f.id).bind(2, qint64(list));
            while (q.step() == Statement::Row) {
                std::printf("    %6lld f%02llx a%lld t%-4lld %s <%s> | %s | %s\n", q.int64(0), q.int64(1), q.int64(2), q.int64(3), qPrintable(q.text(4)),
                            qPrintable(q.text(5)), qPrintable(q.text(6)), qPrintable(q.text(7).left(70)));
            }
        }
        app.quit();
    });
    QObject::connect(run, &ImapRun::bodyFetched, &app, [](qint64 message, bool ok) {
        std::printf("body of %lld: %s\n", message, ok ? "ok" : "failed");
    });
    QObject::connect(run, &ImapRun::partFetched, &app, [](qint64 message, const QString &part, const QString &file) {
        std::printf("part %s of %lld: %s\n", qPrintable(part), message, file.isEmpty() ? "failed" : qPrintable(file));
    });
    run->start();
    app.exec();
    return result;
}
