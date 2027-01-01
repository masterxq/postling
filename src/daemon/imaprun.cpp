// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "imaprun.h"
#include "mime.h"

#include <KIMAP/AppendJob>
#include <KIMAP/CapabilitiesJob>
#include <KIMAP/CopyJob>
#include <KIMAP/ExpungeJob>
#include <KIMAP/FetchJob>
#include <KIMAP/ListJob>
#include <KIMAP/LoginJob>
#include <KIMAP/LogoutJob>
#include <KIMAP/MoveJob>
#include <KIMAP/SearchJob>
#include <KIMAP/SelectJob>
#include <KIMAP/Session>
#include <KIMAP/StoreJob>
#include <KSMTP/LoginJob>
#include <KSMTP/SendJob>
#include <KSMTP/Session>
#include <KMime/Content>
#include <KMime/Message>

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QPointer>
#include <QSaveFile>

#include <memory>

Q_LOGGING_CATEGORY(POSTLING_SYNC, "postling.sync", QtInfoMsg)

namespace Postling
{

namespace
{

constexpr int HeaderChunk = 200;
constexpr int BodyChunk = 25;
// The server is not worth more waiting for its answer to the logout.
constexpr int LogoutMs = 2000;
// A server that says nothing for this long is gone.
constexpr int SilenceMs = 5000;
// The same for the server for sending, with the display on ...
constexpr int SmtpAnswerMs = 40000;
// ... and while it has the message: a large one takes its time, and it may
// check it before it answers.
constexpr int SmtpSendMs = 30 * 60 * 1000;

FolderRole roleFromFlags(const QList<QByteArray> &flags)
{
    for (const QByteArray &f : flags) {
        const QByteArray flag = f.toLower();
        if (flag == "\\drafts") {
            return FolderRole::Drafts;
        } else if (flag == "\\sent") {
            return FolderRole::Sent;
        } else if (flag == "\\archive") {
            return FolderRole::Archive;
        } else if (flag == "\\junk") {
            return FolderRole::Spam;
        } else if (flag == "\\trash") {
            return FolderRole::Trash;
        }
    }
    return FolderRole::None;
}

bool hasFlag(const QList<QByteArray> &flags, const char *name)
{
    for (const QByteArray &f : flags) {
        if (f.compare(name, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    return false;
}

// The text of a part from its encoded body and what the structure said.
QString decodePart(const QByteArray &encoded, const Part &part)
{
    KMime::Content content;
    QByteArray head = "Content-Type: " + part.type.toLatin1();
    if (!part.charset.isEmpty()) {
        head += "; charset=\"" + part.charset.toLatin1() + '"';
    }
    head += '\n';
    if (!part.encoding.isEmpty()) {
        head += "Content-Transfer-Encoding: " + part.encoding.toLatin1() + '\n';
    }
    content.setHead(head);
    content.setBody(KMime::CRLFtoLF(encoded));
    content.parse();
    return content.decodedText();
}

// The bytes of a part as the sender had them.
QByteArray decodeBytes(const QByteArray &encoded, const Part &part)
{
    const QString encoding = part.encoding.toLower();
    if (encoding == QLatin1String("base64")) {
        return QByteArray::fromBase64(encoded);
    }
    if (encoding == QLatin1String("quoted-printable")) {
        KMime::Content content;
        content.setHead("Content-Type: application/octet-stream\nContent-Transfer-Encoding: quoted-printable\n");
        content.setBody(encoded);
        content.parse();
        return content.decodedBody();
    }
    return encoded;
}

KIMAP::ImapSet setOf(const QList<qint64> &uids)
{
    KIMAP::ImapSet set;
    set.add(uids);
    return set;
}

QList<qint64> numbersOf(const KIMAP::ImapSet &set)
{
    QList<qint64> result;
    const auto intervals = set.intervals();
    for (const KIMAP::ImapInterval &i : intervals) {
        if (!i.hasDefinedEnd()) {
            return {};
        }
        for (qint64 n = i.begin(); n <= i.end(); ++n) {
            result.append(n);
        }
    }
    return result;
}

bool supported(OperationKind kind)
{
    return kind == OperationKind::StoreFlags || kind == OperationKind::Move || kind == OperationKind::Expunge || kind == OperationKind::FetchBody
        || kind == OperationKind::FetchPart || kind == OperationKind::Append || kind == OperationKind::Send || kind == OperationKind::Search;
}

}

ImapRun::ImapRun(Store &store, qint64 account, const Server &server, const SyncPolicy &policy, QObject *parent)
    : QObject(parent)
    , m_store(store)
    , m_account(account)
    , m_server(server)
    , m_policy(policy)
{
    m_patience.setSingleShot(true);
    m_patience.setTimerType(Qt::PreciseTimer);
    connect(&m_patience, &QTimer::timeout, this, &ImapRun::giveUp);
}

ImapRun::~ImapRun()
{
    m_server.password.fill(QChar(0));
}

void ImapRun::start()
{
    login();
}

void ImapRun::stop()
{
    m_stop = true;
}

void ImapRun::abort(bool connectionDead)
{
    m_stop = true;
    if (m_over || (m_changing && !connectionDead)) {
        return;
    }
    if (m_sending) {
        // Perhaps the message is there and only the answer is missing.
        if (connectionDead) {
            m_lost = true;
            if (m_sendPatience && m_sendPatience->remainingTime() > SilenceMs) {
                m_sendPatience->start(SilenceMs);
            }
        }
        return;
    }
    if (m_done || (!m_smtpSession && (!m_heard.isValid() || m_heard.hasExpired(SilenceMs)))) {
        giveUp();
        return;
    }
    // The server answers, there was only not enough time.
    qCInfo(POSTLING_SYNC) << "account" << m_account << "cut short, the rest waits for the next run";
    m_done = true;
    m_cut = true;
    m_store.removeFilesOfGone();
    m_store.setAccountState(m_account, AccountState::Ok, QString());
    if (m_folderTouched) {
        m_store.updateCounts(m_folder.id);
        Q_EMIT folderChanged(m_folder.id);
    }
    m_session->close();
    over(AccountState::Ok, QString(), false);
}

void ImapRun::over(AccountState state, const QString &error, bool complete)
{
    if (m_over) {
        return;
    }
    m_over = true;
    m_patience.stop();
    Q_EMIT finished(state, error, complete);
    deleteLater();
}

bool ImapRun::outOfTime() const
{
    return m_stop || (m_policy.deadline && QDateTime::currentMSecsSinceEpoch() >= m_policy.deadline);
}

void ImapRun::expect(KJob *job)
{
    // Long answers come in pieces.
    if (auto *fetch = qobject_cast<KIMAP::FetchJob *>(job)) {
        connect(fetch, &KIMAP::FetchJob::messagesAvailable, this, [this] {
            m_heard.start();
            if (!m_done && m_patience.isActive()) {
                m_patience.start(m_policy.answerMs);
            }
        });
    }
    if (dark() && !m_changing) {
        m_patience.start(m_policy.answerMs);
    }
}

void ImapRun::heard()
{
    m_heard.start();
    m_patience.stop();
}

void ImapRun::giveUp()
{
    if (m_done) {
        // Logging out: everything is done.
        over(AccountState::Ok, QString(), m_complete);
        return;
    }
    fail(AccountState::Unreachable, QStringLiteral("no answer from %1:%2").arg(m_server.host).arg(m_server.port));
}

void ImapRun::then(KJob *job, Next next)
{
    expect(job);
    connect(job, &KJob::result, this, [this, next = std::move(next)](KJob *job) {
        if (m_done) {
            return;
        }
        heard();
        if (job->error()) {
            const bool lost = !m_session || m_session->state() == KIMAP::Session::Disconnected;
            fail(lost ? AccountState::Unreachable : AccountState::Failed, job->errorString());
            return;
        }
        next();
    });
    job->start();
}

void ImapRun::attempt(KJob *job, Done done)
{
    expect(job);
    connect(job, &KJob::result, this, [this, done = std::move(done)](KJob *job) {
        if (m_done) {
            return;
        }
        heard();
        if (job->error() && (!m_session || m_session->state() == KIMAP::Session::Disconnected)) {
            fail(AccountState::Unreachable, job->errorString());
            return;
        }
        if (job->error()) {
            qCWarning(POSTLING_SYNC) << "account" << m_account << "refused:" << job->errorString();
        }
        done(!job->error());
    });
    job->start();
}

void ImapRun::fail(AccountState state, const QString &error)
{
    if (m_done) {
        return;
    }
    if (m_sending) {
        // The message goes out over another connection.
        m_lost = true;
        return;
    }
    m_done = true;
    m_patience.stop();
    m_store.removeFilesOfGone();
    // Without a connection the queue waits as it is; tries count only
    // when the server was there and something still went wrong.
    if (state == AccountState::Failed) {
        m_store.operationsFailed(m_account);
    }
    qCWarning(POSTLING_SYNC) << "account" << m_account << "failed:" << int(state) << error;
    m_store.setAccountState(m_account, state, error);
    if (m_folderTouched) {
        m_store.updateCounts(m_folder.id);
        Q_EMIT folderChanged(m_folder.id);
    }
    if (m_session) {
        m_session->close();
    }
    over(state, error, false);
}

void ImapRun::finish()
{
    if (m_done) {
        return;
    }
    // What the user did while the run was at work goes out before it ends.
    if (!m_stop && !m_ending && m_passes < 5 && m_store.hasOperations(m_account)) {
        ++m_passes;
        m_ending = true;
        runOperations();
        return;
    }
    logout();
}

void ImapRun::logout()
{
    m_done = true;
    m_store.removeFilesOfGone();
    // A run that was cut short has not looked everywhere for new mail.
    if (!m_policy.tasksOnly && !m_cut) {
        m_store.setAccountSynced(m_account, QDateTime::currentSecsSinceEpoch());
    }
    m_store.setAccountState(m_account, AccountState::Ok, QString());
    auto *logout = new KIMAP::LogoutJob(m_session);
    // Whether the server answers the logout or not, the run is over.
    connect(logout, &KJob::result, this, [this] {
        over(AccountState::Ok, QString(), m_complete);
    });
    m_patience.start(LogoutMs);
    logout->start();
}

void ImapRun::login()
{
    m_session = new KIMAP::Session(m_server.host, quint16(m_server.port), this);
    m_session->setTimeout(40);
    connect(m_session, &KIMAP::Session::connectionFailed, this, [this] {
        fail(AccountState::Unreachable, QStringLiteral("cannot connect to %1:%2").arg(m_server.host).arg(m_server.port));
    });
    connect(m_session, &KIMAP::Session::connectionLost, this, [this] {
        fail(AccountState::Unreachable, QStringLiteral("connection to %1 lost").arg(m_server.host));
    });
    if (m_policy.answerMs > 0) {
        m_patience.start(m_policy.answerMs);
        connect(m_session, &KIMAP::Session::stateChanged, this, [this](KIMAP::Session::State state) {
            if (state == KIMAP::Session::NotAuthenticated && !m_done) {
                m_patience.start(m_policy.answerMs);
            }
        });
    }

    auto *login = new KIMAP::LoginJob(m_session);
    login->setUserName(m_server.userName);
    login->setPassword(m_server.password);
    if (m_server.socketType.compare(QLatin1String("SSL"), Qt::CaseInsensitive) == 0) {
        login->setEncryptionMode(KIMAP::LoginJob::SSLorTLS);
    } else if (m_server.socketType.compare(QLatin1String("STARTTLS"), Qt::CaseInsensitive) == 0) {
        login->setEncryptionMode(KIMAP::LoginJob::STARTTLS);
    } else {
        login->setEncryptionMode(KIMAP::LoginJob::Unencrypted);
    }
    const bool oauth = m_server.authenticationType.contains(QLatin1String("OAuth"), Qt::CaseInsensitive);
    login->setAuthenticationMode(oauth ? KIMAP::LoginJob::XOAuth2 : KIMAP::LoginJob::Plain);
    connect(login, &KJob::result, this, [this](KJob *job) {
        if (m_done) {
            return;
        }
        heard();
        if (job->error()) {
            const bool noConnection = job->error() == KIMAP::LoginJob::ERR_COULD_NOT_CONNECT || m_session->state() == KIMAP::Session::Disconnected;
            fail(noConnection ? AccountState::Unreachable : AccountState::LoginFailed, job->errorString());
            return;
        }
        m_server.password.fill(QChar(0));
        capabilities();
    });
    login->start();
}

void ImapRun::capabilities()
{
    auto *job = new KIMAP::CapabilitiesJob(m_session);
    then(job, [this, job] {
        m_capabilities = job->capabilities();
        runOperations();
    });
}

void ImapRun::listFolders()
{
    // LIST for the folders and their roles, LSUB for the subscribed ones.
    auto remote = std::make_shared<QHash<QString, Store::RemoteFolder>>();
    auto subscribed = std::make_shared<QSet<QString>>();

    auto *all = new KIMAP::ListJob(m_session);
    all->setOption(KIMAP::ListJob::IncludeUnsubscribed);
    connect(all, &KIMAP::ListJob::mailBoxesReceived, this, [remote](const QList<KIMAP::MailBoxDescriptor> &boxes, const QList<QList<QByteArray>> &flags) {
        for (int i = 0; i < boxes.size(); ++i) {
            const QList<QByteArray> f = flags.value(i);
            Store::RemoteFolder r;
            r.path = boxes.at(i).name;
            r.delimiter = boxes.at(i).separator.isNull() ? QString() : QString(boxes.at(i).separator);
            r.selectable = !hasFlag(f, "\\Noselect") && !hasFlag(f, "\\NonExistent");
            r.role = roleFromFlags(f);
            // Gmail's "All Mail" holds every message a second time.
            if (hasFlag(f, "\\All") || hasFlag(f, "\\Flagged") || hasFlag(f, "\\Important")) {
                r.subscribed = false;
            }
            remote->insert(r.path, r);
        }
    });
    then(all, [this, remote, subscribed] {
        auto *sub = new KIMAP::ListJob(m_session);
        sub->setOption(KIMAP::ListJob::NoOption);
        connect(sub, &KIMAP::ListJob::mailBoxesReceived, this, [subscribed](const QList<KIMAP::MailBoxDescriptor> &boxes, const QList<QList<QByteArray>> &) {
            for (const KIMAP::MailBoxDescriptor &box : boxes) {
                subscribed->insert(box.name);
            }
        });
        then(sub, [this, remote, subscribed] {
            QList<Store::RemoteFolder> list;
            for (Store::RemoteFolder r : std::as_const(*remote)) {
                // Servers without subscriptions list nothing: take all then.
                // The inbox is always wanted.
                const bool isInbox = r.path.compare(QLatin1String("INBOX"), Qt::CaseInsensitive) == 0;
                r.subscribed = r.subscribed && (subscribed->isEmpty() || subscribed->contains(r.path) || isInbox);
                list.append(r);
            }
            if (!m_store.reconcileFolders(m_account, list)) {
                fail(AccountState::Failed, m_store.errorText());
                return;
            }
            Q_EMIT foldersChanged(m_account);
            m_folders.clear();
            for (const Store::Folder &f : m_store.folders(m_account)) {
                if (f.sync && f.selectable && (!m_policy.inboxOnly || f.notify)) {
                    m_folders.append(f);
                }
            }
            nextFolder();
        });
    });
}

void ImapRun::nextFolder()
{
    if (m_folders.isEmpty()) {
        finish();
        return;
    }
    if (outOfTime()) {
        m_complete = false;
        m_cut = true;
        finish();
        return;
    }
    m_folder = m_folders.takeFirst();
    m_folderTouched = false;
    m_missing.clear();
    m_bodyGroups.clear();
    selectFolder();
}

void ImapRun::selectFolder()
{
    m_writable = 0;
    auto *select = new KIMAP::SelectJob(m_session);
    select->setMailBox(m_folder.path);
    select->setOpenReadOnly(true);
    select->setCondstoreEnabled(m_capabilities.contains(QLatin1String("CONDSTORE"), Qt::CaseInsensitive));
    then(select, [this, select] {
        m_uidValidity = select->uidValidity();
        m_uidNext = select->nextUid();
        m_modSeq = qint64(select->highestModSequence());
        m_exists = select->messageCount();
        if (m_folder.uidValidity && m_folder.uidValidity != m_uidValidity) {
            qCInfo(POSTLING_SYNC) << "folder" << m_folder.path << "has a new UIDVALIDITY, starting over";
            m_store.resetFolder(m_folder.id);
            m_folder = m_store.folder(m_folder.id);
            m_folderTouched = true;
        }
        m_firstSync = m_folder.uidValidity == 0;
        findChanges();
    });
}

void ImapRun::findChanges()
{
    const QList<qint64> local = m_store.uids(m_folder.id);
    // Messages moved or deleted here that the server still has.
    const QSet<qint64> leaving = m_store.leavingUids(m_folder.id);
    const bool backlog = m_folder.backfill != 1;

    if (m_exists == 0) {
        if (!local.isEmpty()) {
            m_store.removeUids(m_folder.id, local);
            m_folderTouched = true;
        }
        folderDone();
        return;
    }
    if (!m_firstSync && !backlog && m_uidNext == m_folder.uidNext && m_exists == local.size() && m_modSeq != 0 && m_modSeq == m_folder.highestModSeq) {
        // Nothing arrived, nothing went away, no flag changed.
        fetchBodies();
        return;
    }

    auto fullList = [this, local, leaving] {
        auto *search = new KIMAP::SearchJob(m_session);
        search->setUidBased(true);
        search->setTerm(KIMAP::Term(KIMAP::Term::All, QString()));
        then(search, [this, search, local, leaving] {
            const QList<qint64> results = search->results();
            const QSet<qint64> server(results.constBegin(), results.constEnd());
            QSet<qint64> have(local.constBegin(), local.constEnd());
            have.unite(leaving);
            QList<qint64> removed;
            for (qint64 uid : local) {
                if (!server.contains(uid)) {
                    removed.append(uid);
                }
            }
            if (!removed.isEmpty()) {
                m_store.removeUids(m_folder.id, removed);
                m_folderTouched = true;
            }
            m_missing.clear();
            for (qint64 uid : results) {
                if (!have.contains(uid)) {
                    m_missing.append(uid);
                }
            }
            std::sort(m_missing.begin(), m_missing.end(), std::greater<qint64>());
            m_headersLeft = m_policy.headersPerFolder;
            fetchHeaders();
        });
    };

    if (m_firstSync || backlog || m_folder.uidNext <= 0) {
        fullList();
        return;
    }
    // Usual case: a few new messages. Ask only for those; the whole list is
    // needed only when the count shows that messages went away.
    auto *search = new KIMAP::SearchJob(m_session);
    search->setUidBased(true);
    search->setTerm(KIMAP::Term(KIMAP::Term::Uid, KIMAP::ImapSet(m_folder.uidNext, 0)));
    then(search, [this, search, local, leaving, fullList] {
        QList<qint64> fresh;
        const QList<qint64> results = search->results();
        for (qint64 uid : results) {
            // "n:*" also names the last message when it is older than n.
            if (uid >= m_folder.uidNext && !leaving.contains(uid)) {
                fresh.append(uid);
            }
        }
        if (m_exists != local.size() + leaving.size() + fresh.size()) {
            fullList();
            return;
        }
        m_missing = fresh;
        std::sort(m_missing.begin(), m_missing.end(), std::greater<qint64>());
        m_headersLeft = m_policy.headersPerFolder;
        fetchHeaders();
    });
}

void ImapRun::fetchHeaders()
{
    if (m_missing.isEmpty() || m_headersLeft <= 0 || outOfTime()) {
        if (!m_missing.isEmpty()) {
            m_complete = false;
            m_cut = m_cut || outOfTime();
        }
        // Where the stored headers end; 1 when none is missing.
        const qint64 backfill = m_missing.isEmpty() ? 1 : m_missing.first() + 1;
        if (backfill != m_folder.backfill) {
            m_store.setFolderBackfill(m_folder.id, backfill);
            m_folder.backfill = backfill;
        }
        fetchFlags();
        return;
    }
    const int count = qMin(qMin(HeaderChunk, m_headersLeft), int(m_missing.size()));
    KIMAP::ImapSet set;
    set.add(m_missing.mid(0, count));
    auto headers = std::make_shared<QHash<qint64, Header>>();

    auto *fields = new KIMAP::FetchJob(m_session);
    fields->setUidBased(true);
    fields->setSequenceSet(set);
    KIMAP::FetchJob::FetchScope fieldScope;
    fieldScope.mode = KIMAP::FetchJob::FetchScope::Headers;
    fields->setScope(fieldScope);
    connect(fields, &KIMAP::FetchJob::messagesAvailable, this, [headers](const QMap<qint64, KIMAP::Message> &messages) {
        for (const KIMAP::Message &m : messages) {
            if (m.uid <= 0) {
                continue;
            }
            Header &h = (*headers)[m.uid];
            h.uid = m.uid;
            h.size = m.size;
            h.flags = Mime::flagsFromImap(m.flags);
            if (m.message) {
                Mime::readHeaders(*m.message, &h);
            }
            // When the server got the message
            const QDateTime arrived = m.attributes.value("INTERNALDATE").toDateTime();
            if (arrived.isValid()) {
                h.received = arrived.toSecsSinceEpoch();
            }
        }
    });
    then(fields, [this, set, headers, count] {
        auto *structure = new KIMAP::FetchJob(m_session);
        structure->setUidBased(true);
        structure->setSequenceSet(set);
        KIMAP::FetchJob::FetchScope scope;
        scope.mode = KIMAP::FetchJob::FetchScope::Structure;
        structure->setScope(scope);
        connect(structure, &KIMAP::FetchJob::messagesAvailable, this, [headers](const QMap<qint64, KIMAP::Message> &messages) {
            for (const KIMAP::Message &m : messages) {
                const auto it = headers->find(m.uid);
                if (it != headers->end() && m.message) {
                    it->parts = Mime::partsOf(*m.message);
                }
            }
        });
        then(structure, [this, headers, count] {
            QList<Header> list;
            const qint64 now = QDateTime::currentSecsSinceEpoch();
            // In the order of arrival, so that conversations grow forwards.
            for (int i = count - 1; i >= 0; --i) {
                const auto it = headers->constFind(m_missing.at(i));
                if (it == headers->constEnd()) {
                    continue; // gone since the search
                }
                Header h = *it;
                if (h.received <= 0) {
                    h.received = h.date > 0 ? h.date : now;
                }
                // A message without a date of its own, or with one in the
                // future, stands where it arrived: not on top as if new.
                if (h.date <= 0 || h.date > h.received + 86400) {
                    h.date = h.received;
                }
                list.append(h);
            }
            // Older messages that are only now caught up on are not news.
            if (!m_store.addMessages(m_folder.id, list, nullptr, m_folder.uidNext)) {
                fail(AccountState::Failed, m_store.errorText());
                return;
            }
            m_folderTouched = m_folderTouched || !list.isEmpty();
            m_missing.remove(0, count);
            m_headersLeft -= count;
            fetchHeaders();
        });
    });
}

void ImapRun::fetchFlags()
{
    const bool condstore = m_modSeq != 0 && m_folder.highestModSeq != 0;
    if (m_firstSync || (condstore && m_modSeq == m_folder.highestModSeq)) {
        fetchBodies();
        return;
    }
    auto *flags = new KIMAP::FetchJob(m_session);
    flags->setUidBased(true);
    KIMAP::FetchJob::FetchScope scope;
    scope.mode = KIMAP::FetchJob::FetchScope::Flags;
    if (condstore) {
        flags->setSequenceSet(KIMAP::ImapSet(1, 0));
        scope.changedSince = quint64(m_folder.highestModSeq);
    } else {
        // Without CONDSTORE the server cannot say what changed: look at the
        // newest messages only, older ones rarely change.
        const qint64 highest = m_store.highestUid(m_folder.id);
        flags->setSequenceSet(KIMAP::ImapSet(qMax<qint64>(1, highest - 2000), 0));
    }
    flags->setScope(scope);
    auto changed = std::make_shared<QHash<qint64, int>>();
    connect(flags, &KIMAP::FetchJob::messagesAvailable, this, [changed](const QMap<qint64, KIMAP::Message> &messages) {
        for (const KIMAP::Message &m : messages) {
            if (m.uid > 0) {
                changed->insert(m.uid, Mime::flagsFromImap(m.flags));
            }
        }
    });
    then(flags, [this, changed] {
        if (!changed->isEmpty()) {
            m_store.setFlags(m_folder.id, *changed);
            m_folderTouched = true;
        }
        fetchBodies();
    });
}

void ImapRun::fetchBodies()
{
    m_bodyGroups.clear();
    if (m_policy.bodySince <= 0 || m_policy.bodiesPerFolder <= 0 || outOfTime()) {
        folderDone();
        return;
    }
    // One FETCH names the same sections for all its messages: group the
    // messages by the sections their text is in.
    QHash<QString, QList<Store::BodyRequest>> groups;
    const QList<Store::BodyRequest> wanted = m_store.messagesWithoutBody(m_folder.id, m_policy.bodySince, m_policy.maxTextBytes, m_policy.bodiesPerFolder);
    for (const Store::BodyRequest &r : wanted) {
        if (r.parts.isEmpty()) {
            m_store.setBodyEmpty(r.message);
            m_folderTouched = true;
            continue;
        }
        QStringList ids;
        for (const Part &p : r.parts) {
            ids.append(p.partId);
        }
        groups[ids.join(QLatin1Char(' '))].append(r);
    }
    for (const QList<Store::BodyRequest> &group : std::as_const(groups)) {
        for (int i = 0; i < group.size(); i += BodyChunk) {
            m_bodyGroups.append(group.mid(i, BodyChunk));
        }
    }
    if (wanted.size() >= m_policy.bodiesPerFolder) {
        m_complete = false;
    }
    fetchBodyGroup();
}

void ImapRun::fetchBodyGroup()
{
    if (m_bodyGroups.isEmpty()) {
        folderDone();
        return;
    }
    if (outOfTime()) {
        m_complete = false;
        folderDone();
        return;
    }
    fetchBodiesOf(m_bodyGroups.takeFirst(), [this](bool) {
        fetchBodyGroup();
    });
}

void ImapRun::fetchBodiesOf(const QList<Store::BodyRequest> &group, Done done)
{
    auto byUid = std::make_shared<QHash<qint64, Store::BodyRequest>>();
    KIMAP::ImapSet set;
    for (const Store::BodyRequest &r : group) {
        byUid->insert(r.uid, r);
        set.add(r.uid);
    }
    auto *fetch = new KIMAP::FetchJob(m_session);
    fetch->setUidBased(true);
    fetch->setSequenceSet(set);
    KIMAP::FetchJob::FetchScope scope;
    scope.mode = KIMAP::FetchJob::FetchScope::Content;
    for (const Part &p : group.first().parts) {
        scope.parts.append(p.partId.toLatin1());
    }
    fetch->setScope(scope);
    connect(fetch, &KIMAP::FetchJob::messagesAvailable, this, [this, byUid](const QMap<qint64, KIMAP::Message> &messages) {
        for (const KIMAP::Message &m : messages) {
            const auto it = byUid->constFind(m.uid);
            if (it == byUid->constEnd()) {
                continue;
            }
            QString plain;
            QString html;
            for (const Part &p : it->parts) {
                const auto content = m.parts.value(p.partId.toLatin1());
                if (!content) {
                    continue;
                }
                (p.kind == Part::HtmlBody ? html : plain) = decodePart(content->body(), p);
            }
            // A message with HTML only: its words are still wanted, for the
            // preview, the search and the quote of a reply.
            if (plain.isEmpty() && !html.isEmpty()) {
                plain = Mime::htmlToText(html);
            }
            m_store.setBody(it->message, plain, html, Mime::preview(plain));
            m_folderTouched = true;
        }
    });
    attempt(fetch, std::move(done));
}

/*
 * The queue. Operations are taken from its head; those that follow each
 * other and do the same in the same folder go to the server as one command.
 * An operation the server refuses is dropped: asking again would not help.
 * When the connection breaks, the queue stays as it is.
 */
void ImapRun::runOperations()
{
    if (m_lost) {
        fail(AccountState::Unreachable, QStringLiteral("connection to %1 lost").arg(m_server.host));
        return;
    }
    if (m_done) {
        return;
    }
    m_batch.clear();
    QList<Store::Operation> queue;
    for (const Store::Operation &o : m_store.operations(m_account)) {
        if (supported(o.kind) && !m_skip.contains(o.id)) {
            queue.append(o);
        }
    }
    // The rest of the queue waits for the next run when the time is up:
    // nothing is begun that the end of the window could cut in two.
    if (queue.isEmpty() || outOfTime()) {
        afterOperations();
        return;
    }
    // Uploading and sending need no folder selected.
    if (queue.first().kind == OperationKind::Append || queue.first().kind == OperationKind::Send) {
        m_batch.append(queue.first());
        if (queue.first().kind == OperationKind::Append) {
            doAppend();
        } else {
            doSend();
        }
        return;
    }
    if (queue.first().kind == OperationKind::Search) {
        m_batch.append(queue.first());
        selectForWork(queue.first().folder, [this](bool ok) {
            if (ok) {
                doSearch();
            } else {
                Q_EMIT searchDone(m_batch.first().folder, m_batch.first().text, {});
                batchDone();
            }
        });
        return;
    }
    // Where the message of an operation is on the server now.
    auto locate = [this](const Store::Operation &o, qint64 *folder, qint64 *uid) {
        // Changes are done in the order they were made: a flag set before a
        // move goes to the folder the message was in then.
        if (o.kind == OperationKind::Move || o.kind == OperationKind::Expunge || (o.kind == OperationKind::StoreFlags && o.uid)) {
            *folder = o.folder;
            *uid = o.uid;
        } else {
            const Store::MessageRef m = m_store.messageRef(o.message);
            *folder = m.folder;
            *uid = m.uid;
        }
        return *folder && *uid;
    };
    qint64 folder = 0;
    QList<qint64> uids;
    QList<Store::Operation> dead;
    for (const Store::Operation &o : std::as_const(queue)) {
        qint64 f = 0;
        qint64 uid = 0;
        if (o.kind == OperationKind::Append || o.kind == OperationKind::Send || o.kind == OperationKind::Search) {
            break;
        }
        if (!locate(o, &f, &uid)) {
            if (m_batch.isEmpty()) {
                dead.append(o);
                continue;
            }
            break;
        }
        if (!m_batch.isEmpty()) {
            const Store::Operation &first = m_batch.first();
            const bool single = first.kind == OperationKind::FetchBody || first.kind == OperationKind::FetchPart;
            if (single || o.kind != first.kind || f != folder || o.arg != first.arg || uids.contains(uid)) {
                break;
            }
        }
        folder = f;
        uids.append(uid);
        m_batch.append(o);
        m_batch.last().uid = uid;
    }
    for (const Store::Operation &o : std::as_const(dead)) {
        if (o.kind == OperationKind::Move) {
            m_store.moveDone(o, 0);
        } else if (o.kind == OperationKind::FetchBody) {
            Q_EMIT bodyFetched(o.message, false);
        } else if (o.kind == OperationKind::FetchPart) {
            Q_EMIT partFetched(o.message, o.text, QString());
        }
    }
    m_store.finishOperations(dead);
    if (m_batch.isEmpty()) {
        runOperations();
        return;
    }
    selectForWork(folder, [this, folder, uids](bool ok) {
        if (!ok) {
            // The folder is gone, and its messages with it.
            for (const Store::Operation &o : std::as_const(m_batch)) {
                if (o.kind == OperationKind::Move) {
                    m_store.moveDone(o, 0);
                } else if (o.kind == OperationKind::FetchBody) {
                    Q_EMIT bodyFetched(o.message, false);
                } else if (o.kind == OperationKind::FetchPart) {
                    Q_EMIT partFetched(o.message, o.text, QString());
                }
            }
            batchDone();
            return;
        }
        switch (m_batch.first().kind) {
        case OperationKind::StoreFlags:
            m_touched.insert(folder);
            doFlags(uids);
            break;
        case OperationKind::Move:
            m_touched.insert(folder);
            m_touched.insert(m_batch.first().arg);
            doMove(uids);
            break;
        case OperationKind::Expunge:
            m_touched.insert(folder);
            doExpunge(uids);
            break;
        case OperationKind::FetchBody:
            doFetchBody();
            break;
        case OperationKind::FetchPart:
            doFetchPart();
            break;
        default:
            batchDone();
        }
    });
}

void ImapRun::doSearch()
{
    const Store::Operation op = m_batch.first();
    auto *search = new KIMAP::SearchJob(m_session);
    search->setUidBased(true);
    // Every word must be in the message: in the subject, the people or
    // the text. Not anywhere (TEXT): that also finds it in the technical
    // header lines, and the user sees hits without the word.
    const QStringList words = op.text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QList<KIMAP::Term> terms;
    for (const QString &word : words) {
        QList<KIMAP::Term> places;
        for (KIMAP::Term::SearchKey key : {KIMAP::Term::Subject, KIMAP::Term::From, KIMAP::Term::To, KIMAP::Term::Cc, KIMAP::Term::Body}) {
            places.append(KIMAP::Term(key, word));
        }
        terms.append(KIMAP::Term(KIMAP::Term::Or, places));
    }
    search->setTerm(terms.size() == 1 ? terms.first() : KIMAP::Term(KIMAP::Term::And, terms));
    attempt(search, [this, search, op](bool ok) {
        QList<qint64> uids = ok ? search->results() : QList<qint64>();
        std::sort(uids.begin(), uids.end(), std::greater<qint64>());
        // More than this nobody reads through.
        uids.resize(qMin<qsizetype>(uids.size(), 500));
        Q_EMIT searchDone(op.folder, op.text, m_store.rowsForUids(op.folder, uids));
        batchDone();
    });
}

void ImapRun::doAppend()
{
    const Store::Operation op = m_batch.first();
    const Store::MessageRef m = m_store.messageRef(op.message);
    const QByteArray raw = m_store.raw(op.message);
    const Store::Folder folder = m_store.folder(m.folder);
    if (!m.id || raw.isEmpty() || !folder.id || folder.role == FolderRole::Outbox) {
        batchDone();
        return;
    }
    auto *append = new KIMAP::AppendJob(m_session);
    append->setMailBox(folder.path);
    append->setFlags(Mime::flagsToImap(m.flags));
    append->setContent(raw);
    m_changing = true;
    attempt(append, [this, append, op, folder](bool ok) {
        m_changing = false;
        if (ok) {
            m_touched.insert(folder.id);
            if (append->uid() > 0) {
                m_store.localUploaded(op.message, append->uid(), folder.id);
            } else {
                // The server did not say where it is: the next look at the
                // folder brings it.
                m_store.removeLocal(op.message);
            }
            Q_EMIT folderChanged(folder.id);
        }
        // Refused (no room, folder gone): the message stays here as it is.
        batchDone();
    });
}

void ImapRun::doSend()
{
    const Store::Operation op = m_batch.first();
    const QByteArray raw = m_store.raw(op.message);
    if (raw.isEmpty()) {
        // Removed from the outbox in the meantime.
        batchDone();
        return;
    }
    if (!m_smtp) {
        sendDone(QStringLiteral("no server for sending"));
        return;
    }
    // The answer may come after this run was given up.
    m_smtp([this, self = QPointer<ImapRun>(this), raw](bool ok, const Server &server, const QString &error) {
        if (!self || m_done) {
            return;
        }
        if (!ok) {
            sendDone(error);
            return;
        }
        auto *session = new KSmtp::Session(server.host, quint16(server.port), this);
        m_smtpSession = session;
        if (server.socketType.compare(QLatin1String("SSL"), Qt::CaseInsensitive) == 0) {
            session->setEncryptionMode(KSmtp::Session::TLS);
        } else if (server.socketType.compare(QLatin1String("STARTTLS"), Qt::CaseInsensitive) == 0) {
            session->setEncryptionMode(KSmtp::Session::STARTTLS);
        } else {
            session->setEncryptionMode(KSmtp::Session::Unencrypted);
        }
        session->setSocketTimeout(SmtpAnswerMs);
        // KSMTP itself waits without a limit after the connection is there.
        const int answerMs = dark() ? m_policy.answerMs : SmtpAnswerMs;
        auto *patience = new QTimer(session);
        patience->setSingleShot(true);
        patience->start(answerMs);
        m_sendPatience = patience;
        auto finished = std::make_shared<bool>(false);
        auto end = [this, session, finished](const QString &error) {
            if (*finished) {
                return;
            }
            *finished = true;
            m_sending = false;
            session->quit();
            session->deleteLater();
            m_smtpSession = nullptr;
            if (!m_done) {
                sendDone(error);
            }
        };
        connect(patience, &QTimer::timeout, this, [end] {
            end(QStringLiteral("no answer from the server for sending"));
        });
        connect(session, &KSmtp::Session::connectionError, this, [end](const QString &error) {
            end(error.isEmpty() ? QStringLiteral("cannot reach the server for sending") : error);
        });
        connect(session, &KSmtp::Session::stateChanged, this, [this, session, server, raw, end, finished, patience, answerMs](KSmtp::Session::State state) {
            if (*finished) {
                return;
            }
            patience->start(answerMs);
            if (state == KSmtp::Session::NotAuthenticated) {
                auto *login = new KSmtp::LoginJob(session);
                login->setUserName(server.userName);
                login->setPassword(server.password);
                const bool oauth = server.authenticationType.contains(QLatin1String("OAuth"), Qt::CaseInsensitive);
                login->setPreferedAuthMode(oauth ? KSmtp::LoginJob::XOAuth2 : KSmtp::LoginJob::Plain);
                connect(login, &KJob::result, this, [end](KJob *job) {
                    if (job->error()) {
                        end(job->errorString().isEmpty() ? QStringLiteral("the server for sending refused the login") : job->errorString());
                    }
                });
                login->start();
            } else if (state == KSmtp::Session::Authenticated) {
                const Mime::Envelope envelope = Mime::envelope(raw);
                auto *send = new KSmtp::SendJob(session);
                send->setFrom(envelope.from);
                send->setTo(envelope.to);
                send->setCc(envelope.cc);
                send->setBcc(envelope.bcc);
                send->setData(Mime::withoutBcc(raw));
                connect(send, &KJob::result, this, [end](KJob *job) {
                    end(job->error() ? (job->errorString().isEmpty() ? QStringLiteral("the server refused the message") : job->errorString()) : QString());
                });
                m_sending = true;
                patience->start(SmtpSendMs);
                send->start();
            } else if (state == KSmtp::Session::Disconnected) {
                end(QStringLiteral("the server for sending closed the connection"));
            }
        });
        session->open();
    });
}

void ImapRun::sendDone(const QString &error)
{
    const Store::Operation op = m_batch.first();
    const qint64 outbox = m_store.messageRef(op.message).folder;
    if (!error.isEmpty()) {
        qCWarning(POSTLING_SYNC) << "account" << m_account << "cannot send message" << op.message << error;
        m_store.setOperationError(op.id, error);
        m_skip.insert(op.id);
        m_batch.clear();
        Q_EMIT sent(op.message, error);
        Q_EMIT folderChanged(outbox);
        runOperations();
        return;
    }
    // The copy for the folder of sent messages. Gmail keeps one itself.
    const qint64 sentFolder = m_store.folderByRole(m_account, FolderRole::Sent);
    const bool serverKeeps = m_capabilities.contains(QLatin1String("X-GM-EXT-1"), Qt::CaseInsensitive);
    m_store.finishOperations(m_batch);
    m_batch.clear();
    if (sentFolder && !serverKeeps) {
        m_store.localSent(op.message, sentFolder);
        Q_EMIT folderChanged(sentFolder);
    } else {
        m_store.removeLocal(op.message);
        if (sentFolder) {
            m_touched.insert(sentFolder);
        }
    }
    if (op.arg) {
        QSet<qint64> folders;
        m_store.queueFlags({op.arg}, op.text == QLatin1String("forward") ? Forwarded : Answered, 0, &folders);
        for (qint64 folder : std::as_const(folders)) {
            Q_EMIT folderChanged(folder);
        }
    }
    Q_EMIT sent(op.message, QString());
    Q_EMIT folderChanged(outbox);
    runOperations();
}

void ImapRun::batchDone()
{
    m_store.finishOperations(m_batch);
    runOperations();
}

void ImapRun::afterOperations()
{
    if (m_ending) {
        logout();
        return;
    }
    if (!m_policy.tasksOnly) {
        listFolders();
        return;
    }
    m_folders.clear();
    for (qint64 id : std::as_const(m_touched)) {
        const Store::Folder f = m_store.folder(id);
        if (f.id && f.sync && f.selectable) {
            m_folders.append(f);
        }
    }
    m_touched.clear();
    if (const Store::Folder f = m_store.folder(m_policy.folder); f.id && f.selectable && !m_ending) {
        m_folders.removeIf([&f](const Store::Folder &other) {
            return other.id == f.id;
        });
        m_folders.append(f);
    }
    nextFolder();
}

void ImapRun::selectForWork(qint64 folder, Done done)
{
    if (m_writable == folder) {
        done(true);
        return;
    }
    const Store::Folder f = m_store.folder(folder);
    if (!f.id) {
        done(false);
        return;
    }
    m_writable = 0;
    auto *select = new KIMAP::SelectJob(m_session);
    select->setMailBox(f.path);
    attempt(select, [this, folder, done = std::move(done)](bool ok) {
        m_writable = ok ? folder : 0;
        done(ok);
    });
}

void ImapRun::storeFlags(const QList<qint64> &uids, int flags, bool set, Done done)
{
    if (!flags) {
        done(true);
        return;
    }
    auto *store = new KIMAP::StoreJob(m_session);
    store->setUidBased(true);
    store->setSequenceSet(setOf(uids));
    store->setFlags(Mime::flagsToImap(flags));
    store->setMode(set ? KIMAP::StoreJob::AppendFlags : KIMAP::StoreJob::RemoveFlags);
    attempt(store, std::move(done));
}

void ImapRun::doFlags(const QList<qint64> &uids)
{
    const int set = int(m_batch.first().arg >> 16);
    const int clear = int(m_batch.first().arg & 0xffff);
    storeFlags(uids, set, true, [this, uids, clear](bool) {
        storeFlags(uids, clear, false, [this](bool) {
            batchDone();
        });
    });
}

void ImapRun::doMove(const QList<qint64> &uids)
{
    const Store::Folder target = m_store.folder(m_batch.first().arg);
    // COPYUID names the new UIDs in the order of the old ones.
    std::sort(m_batch.begin(), m_batch.end(), [](const Store::Operation &a, const Store::Operation &b) {
        return a.uid < b.uid;
    });
    auto moved = [this](bool ok, const KIMAP::ImapSet &result) {
        QList<qint64> fresh = numbersOf(result);
        if (!ok || fresh.size() != m_batch.size()) {
            fresh.clear();
        }
        for (int i = 0; i < m_batch.size(); ++i) {
            // Refused: the message is still where it was, and the next look
            // at that folder shows it again.
            m_store.moveDone(m_batch.at(i), fresh.value(i, 0));
        }
        m_batch.clear();
        runOperations();
    };
    if (!target.id) {
        moved(false, {});
        return;
    }
    if (m_capabilities.contains(QLatin1String("MOVE"), Qt::CaseInsensitive)) {
        auto *move = new KIMAP::MoveJob(m_session);
        move->setUidBased(true);
        move->setSequenceSet(setOf(uids));
        move->setMailBox(target.path);
        attempt(move, [move, moved](bool ok) {
            moved(ok, move->resultingUids());
        });
        return;
    }
    auto *copy = new KIMAP::CopyJob(m_session);
    copy->setUidBased(true);
    copy->setSequenceSet(setOf(uids));
    copy->setMailBox(target.path);
    m_changing = true;
    attempt(copy, [this, copy, uids, moved](bool ok) {
        if (!ok) {
            m_changing = false;
            moved(false, {});
            return;
        }
        const KIMAP::ImapSet result = copy->resultingUids();
        expungeOnly(uids, [this, result, moved](bool) {
            m_changing = false;
            moved(true, result);
        });
    });
}

void ImapRun::doExpunge(const QList<qint64> &uids)
{
    // Marks of other messages are taken away for a moment.
    m_changing = true;
    expungeOnly(uids, [this](bool) {
        m_changing = false;
        batchDone();
    });
}

/*
 * Removes these messages of the selected folder for good. EXPUNGE removes
 * every message marked as deleted, also those another program marked and
 * may still want back: their mark is taken away for the moment.
 */
void ImapRun::expungeOnly(const QList<qint64> &uids, Done done)
{
    auto *search = new KIMAP::SearchJob(m_session);
    search->setUidBased(true);
    search->setTerm(KIMAP::Term(KIMAP::Term::Deleted));
    attempt(search, [this, search, uids, done](bool ok) {
        if (!ok) {
            done(false);
            return;
        }
        QList<qint64> others;
        const QList<qint64> marked = search->results();
        for (qint64 uid : marked) {
            if (!uids.contains(uid)) {
                others.append(uid);
            }
        }
        storeFlags(others, others.isEmpty() ? 0 : Deleted, false, [this, uids, others, done](bool cleared) {
            if (!cleared) {
                done(false);
                return;
            }
            storeFlags(uids, Deleted, true, [this, others, done](bool ok) {
                if (!ok) {
                    storeFlags(others, others.isEmpty() ? 0 : Deleted, true, [done](bool) {
                        done(false);
                    });
                    return;
                }
                attempt(new KIMAP::ExpungeJob(m_session), [this, others, done](bool expunged) {
                    storeFlags(others, others.isEmpty() ? 0 : Deleted, true, [done, expunged](bool) {
                        done(expunged);
                    });
                });
            });
        });
    });
}

void ImapRun::doFetchBody()
{
    const qint64 message = m_batch.first().message;
    const Store::BodyRequest request = m_store.bodyRequest(message);
    if (request.parts.isEmpty()) {
        m_store.setBodyEmpty(message);
        Q_EMIT bodyFetched(message, request.message != 0);
        batchDone();
        return;
    }
    fetchBodiesOf({request}, [this, message](bool ok) {
        m_folderTouched = false;
        Statement state(m_store.database(), "SELECT body_state FROM message WHERE id = ?");
        state.bind(1, message);
        ok = ok && state.step() == Statement::Row && state.int64(0) != 0;
        Q_EMIT bodyFetched(message, ok);
        Q_EMIT folderChanged(m_store.messageRef(message).folder);
        batchDone();
    });
}

void ImapRun::doFetchPart()
{
    const Store::Operation op = m_batch.first();
    Part part;
    for (const Part &p : m_store.parts(op.message)) {
        if (p.partId == op.text) {
            part = p;
        }
    }
    // No part id: the whole message, as the server has it.
    const bool whole = op.text.isEmpty();
    if (part.partId.isEmpty() && !whole) {
        Q_EMIT partFetched(op.message, op.text, QString());
        batchDone();
        return;
    }
    auto file = std::make_shared<QString>();
    if (whole) {
        auto *fetch = new KIMAP::FetchJob(m_session);
        fetch->setUidBased(true);
        fetch->setSequenceSet(KIMAP::ImapSet(op.uid));
        KIMAP::FetchJob::FetchScope scope;
        scope.mode = KIMAP::FetchJob::FetchScope::Content;
        fetch->setScope(scope);
        connect(fetch, &KIMAP::FetchJob::messagesAvailable, this, [op, file](const QMap<qint64, KIMAP::Message> &messages) {
            for (const KIMAP::Message &m : messages) {
                if (m.uid != op.uid || !m.message) {
                    continue;
                }
                const QString path = partFile(op.message, QStringLiteral("0"), QStringLiteral("message.eml"));
                QDir().mkpath(QFileInfo(path).absolutePath());
                QSaveFile out(path);
                if (out.open(QIODevice::WriteOnly) && out.write(m.message->encodedContent()) >= 0 && out.commit()) {
                    *file = path;
                }
            }
        });
        attempt(fetch, [this, op, file](bool) {
            Q_EMIT partFetched(op.message, op.text, *file);
            batchDone();
        });
        return;
    }
    auto *fetch = new KIMAP::FetchJob(m_session);
    fetch->setUidBased(true);
    fetch->setSequenceSet(KIMAP::ImapSet(op.uid));
    KIMAP::FetchJob::FetchScope scope;
    scope.mode = KIMAP::FetchJob::FetchScope::Content;
    scope.parts.append(part.partId.toLatin1());
    fetch->setScope(scope);
    connect(fetch, &KIMAP::FetchJob::messagesAvailable, this, [this, op, part, file](const QMap<qint64, KIMAP::Message> &messages) {
        for (const KIMAP::Message &m : messages) {
            const auto content = m.parts.value(part.partId.toLatin1());
            if (m.uid != op.uid || !content) {
                qCWarning(POSTLING_SYNC) << "part" << part.partId << "of uid" << op.uid << "is not in the answer for uid" << m.uid << m.parts.keys();
                continue;
            }
            const QString path = partFile(op.message, part.partId, part.name);
            QDir().mkpath(QFileInfo(path).absolutePath());
            QSaveFile out(path);
            if (out.open(QIODevice::WriteOnly) && out.write(decodeBytes(content->body(), part)) >= 0 && out.commit()) {
                m_store.setPartLocal(op.message, part.partId, true);
                *file = path;
            } else {
                qCWarning(POSTLING_SYNC) << "cannot write" << path << out.errorString();
            }
        }
    });
    attempt(fetch, [this, op, file](bool) {
        Q_EMIT partFetched(op.message, op.text, *file);
        batchDone();
    });
}

void ImapRun::folderDone()
{
    m_store.setFolderState(m_folder.id, m_uidValidity, m_uidNext, m_modSeq);
    m_store.setFolderSynced(m_folder.id, QDateTime::currentSecsSinceEpoch());
    if (m_firstSync || !m_folder.notify) {
        // What was there before the account came to this device is not news.
        m_store.markNotified(m_folder.id);
    }
    if (m_folderTouched) {
        m_store.updateCounts(m_folder.id);
        Q_EMIT folderChanged(m_folder.id);
        m_folderTouched = false;
    }
    nextFolder();
}

}
