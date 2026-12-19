// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QString>

namespace Postling
{
class Database;

// Version of the table layout. Readers refuse any other version; the
// service upgrades older databases in place.
constexpr int SchemaVersion = 1;

inline constexpr char ServiceName[] = "io.github.masterxq.Postling1";
inline constexpr char ObjectPath[] = "/io/github/masterxq/Postling1";
inline constexpr char Interface[] = "io.github.masterxq.Postling1";
// Identity of the service towards KOnlineAccounts and lull.
inline constexpr char ServiceAppId[] = "io.github.masterxq.postlingd";
inline constexpr char AppId[] = "io.github.masterxq.postling";

// $XDG_DATA_HOME/postling/mail.db
QString databasePath();
// $XDG_CACHE_HOME/postling/parts: attachments and inline images, one file
// per part: <message row>/<part id>/<file name>.
QString partsPath();
// The file of a part of a message; name is the file name the sender gave.
QString partFile(qint64 message, const QString &partId, const QString &name);
// Order of part ids as the parts are in the message: "2" before "10",
// "1.2" before "2".
bool partIdLess(const QString &a, const QString &b);

// Flags of a message, as stored in message.flags.
enum MessageFlag : int {
    Seen = 1 << 0,
    Flagged = 1 << 1,
    Answered = 1 << 2,
    Forwarded = 1 << 3,
    Draft = 1 << 4,
    Deleted = 1 << 5,
};

// What a folder is used for (folder.role). At most one folder of an account
// has each role other than None.
enum class FolderRole : int {
    None = 0,
    Inbox = 1,
    Drafts = 2,
    Sent = 3,
    Archive = 4,
    Spam = 5,
    Trash = 6,
    // Not on the server: messages waiting to be sent.
    Outbox = 7,
};

// How much of a message is on the device (message.body_state).
enum class BodyState : int {
    // Headers only.
    None = 0,
    // The text parts are in the table body.
    Loaded = 1,
    // The message has no text part that can be shown.
    Empty = 2,
};

// State of an account (account.state).
enum class AccountState : int {
    Ok = 0,
    // KOnlineAccounts does not let the service use the account.
    AccessDenied = 1,
    // The server refused the user name or password.
    LoginFailed = 2,
    // No connection to the server.
    Unreachable = 3,
    // Another error, see account.error.
    Failed = 4,
};

// What the service still has to do on the server (operation.kind).
enum class OperationKind : int {
    // arg: flags to set (high 16 bits) and to clear (low 16 bits)
    StoreFlags = 1,
    // arg: row of the target folder
    Move = 2,
    Copy = 3,
    // Removes the message for good.
    Expunge = 4,
    // Uploads a local message (draft, sent copy) into its folder.
    Append = 5,
    // Sends a message of the outbox.
    Send = 6,
    // Asked for by the user and not tried again: the text of a message, one
    // part of it (text: the part id) into a file.
    FetchBody = 7,
    FetchPart = 8,
    // Asks the server which messages of a folder hold a text (text: the
    // words).
    Search = 9,
};

namespace Schema
{
// Connection settings of the single writer: WAL, synchronous=NORMAL.
bool configureWriter(Database &db);
// Connection settings of a reader: query_only, busy timeout.
bool configureReader(Database &db);
// Creates the tables or upgrades them to SchemaVersion.
bool createOrUpgrade(Database &db, QString *error);
// user_version of the database, 0 if it is new.
int version(Database &db);
}

}
