// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "engine.h"

#include <QObject>

#ifdef TUXLING
#include <lullclient.h>
#endif

class QTimer;

namespace Postling
{

/*
 * The D-Bus face of the service (io.github.masterxq.Postling1) and its
 * timetable: with lull the runs come in the large windows of lull, without
 * it from a timer.
 */
class Service : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.masterxq.Postling1")

public:
    Service(Store &store, Accounts &accounts, Engine &engine, QObject *parent = nullptr);
    bool start();

public Q_SLOTS:
    // Synchronises all accounts now; the user is waiting.
    Q_SCRIPTABLE void Sync();
    // The look the service takes by itself, asked for by the application
    // while it is in use: new mail, nothing caught up on.
    Q_SCRIPTABLE void Check();
    // Brings one folder up to date, also one that is left out otherwise.
    Q_SCRIPTABLE void SyncFolder(qlonglong folder);
    // Whether a folder is fetched in the background.
    Q_SCRIPTABLE void SetFolderSync(qlonglong folder, bool sync);
    Q_SCRIPTABLE bool IsSyncing(qlonglong account);
    // Opens the account dialog of KOnlineAccounts for a mail account.
    Q_SCRIPTABLE bool RequestAccount(const QString &parentWindow);
    // Messages are rows of the table message; flags are MessageFlag bits.
    Q_SCRIPTABLE void SetFlags(const QList<qlonglong> &messages, int set, int clear);
    Q_SCRIPTABLE void Move(const QList<qlonglong> &messages, qlonglong folder);
    // role: FolderRole (archive, spam, ...). False if an account of the
    // messages has no such folder.
    Q_SCRIPTABLE bool MoveToRole(const QList<qlonglong> &messages, int role);
    Q_SCRIPTABLE void Delete(const QList<qlonglong> &messages);
    // A message written here, see Engine::saveDraft for the keys. Return
    // the row of the stored message, 0 on failure. Sending is answered by
    // Sent.
    Q_SCRIPTABLE qlonglong SaveDraft(const QVariantMap &draft);
    Q_SCRIPTABLE qlonglong SendMessage(const QVariantMap &draft);
    // Searches on the server, see Engine::searchServer; answered by
    // SearchDone once per folder searched.
    Q_SCRIPTABLE void SearchServer(qlonglong folder, const QString &text);
    // The answers are BodyFetched and PartFetched.
    Q_SCRIPTABLE void FetchBody(qlonglong message);
    Q_SCRIPTABLE void FetchPart(qlonglong message, const QString &partId);

Q_SIGNALS:
    Q_SCRIPTABLE void AccountsChanged();
    Q_SCRIPTABLE void FoldersChanged(qlonglong account);
    Q_SCRIPTABLE void FolderChanged(qlonglong folder);
    Q_SCRIPTABLE void SyncingChanged(qlonglong account, bool syncing);
    Q_SCRIPTABLE void BodyFetched(qlonglong message, bool ok);
    Q_SCRIPTABLE void SearchDone(qlonglong folder, const QString &text, const QList<qlonglong> &rows);
    // error is empty when the message was sent.
    Q_SCRIPTABLE void Sent(qlonglong message, const QString &error);
    // file is empty when the part could not be fetched.
    Q_SCRIPTABLE void PartFetched(qlonglong message, const QString &partId, const QString &file);

private:
#ifdef TUXLING
    void windowRun(const Lull::Run &run);
    void windowDone();
#endif

    Store &m_store;
    Accounts &m_accounts;
    Engine &m_engine;
    QTimer *m_timer = nullptr;
#ifdef TUXLING
    Lull::Client *m_lull = nullptr;
    Lull::Run m_run;
    bool m_inRun = false;
    // lull gets its answer before the time of the run is over, whatever the
    // servers and KOnlineAccounts do.
    QTimer *m_limit = nullptr;
#endif
};

}
