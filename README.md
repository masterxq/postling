# Postling

A mail application for phones running Plasma Mobile: IMAP and SMTP, several accounts, offline first.

<p>
<img src="docs/list.png" width="200" alt="Message list">
<img src="docs/message.png" width="200" alt="A message with an attachment">
<img src="docs/compose.png" width="200" alt="Writing a reply">
<img src="docs/drawer.png" width="200" alt="Folders">
</p>

- Conversations, swipe actions, picking several messages, sorting, a filter for unread mail.
- Search on the device (subject, people, text); the server is asked only on request.
- Reading: plain text or HTML without scripts; pictures from the internet only if allowed. Attachments are fetched
  when opened.
- Writing: reply, reply to all, forward, drafts, attachments, signature per account, suggestions from the
  contacts (KPeople).
- Notifications with actions (open, mark as read, delete), quiet time, optionally only for contacts.
- What you do offline (read, star, move, delete, send) is shown at once and reaches the server when it can.

## How it works

- **postlingd** is a systemd user service and the only process that talks to the servers and writes the database
  (`$XDG_DATA_HOME/postling/mail.db`, SQLite). It keeps the headers of all messages and the text of the recent
  ones (3 months by default); older texts and attachments come when opened and leave again when the space for
  them is used up. New mail always arrives.
- **postling**, the application, reads the database itself and asks the service over D-Bus
  (`io.github.masterxq.Postling1`) to change something.
- Fetching: while the system is awake the server reports new mail in the inbox at once (IMAP IDLE). The
  connection is closed before the system sleeps; asleep, mail is fetched in the windows
  [lull](https://github.com/masterxq/lull) gives (every 15 minutes), without lull by a timer. On connections paid
  by volume only new mail and short texts are fetched.
- Accounts are not set up in Postling. They come from KOnlineAccounts (`org.kde.KOnlineAccounts`); server
  settings and passwords are read from there for every connection and not kept.

## What it needs

- Qt 6 (Quick, DBus, WebEngine), KDE Frameworks 6 (Kirigami, Kirigami Addons, I18n, Config, Notifications,
  People, DBusAddons), KMime, KSMTP, SQLite.
- **KIMAP with five patches** (kept fields of BODYSTRUCTURE, more header fields, literals in lists, repeated
  FETCH responses, INTERNALDATE): [pocket-debs](https://github.com/masterxq/pocket-debs), recipe `kimap`.
- **KOnlineAccounts with mail accounts** (the provider "Email" and the D-Bus interfaces
  `org.kde.KOnlineAccounts.IMAP` and `.SMTP`): pocket-debs, recipe `konlineaccounts`. Upstream has neither yet, so
  Postling does not run on a stock distribution.
- Optional, with `-DTUXLING=ON`: lull, and a Kirigami with `Kirigami.BackNavigation` for the system-wide back
  control. Without it Postling fetches by timer and goes back with the button of the page.
- With `-DLINAUTO=ON` (the default; `-DLINAUTO=OFF` builds without): `liblinauto-car`, a small static library of
  [linauto](https://github.com/masterxq/linauto). The service then shows the inboxes on a car display
  (`org.linauto.CarApp1`): the newest messages, a message to read, mark as read.

Packages for Debian testing (arm64) are in the APT registry `codeberg.org/tuxling`.

## Building

    cmake -B build -G Ninja -DCMAKE_INSTALL_PREFIX=/usr [-DTUXLING=ON] [-DLINAUTO=OFF] && ninja -C build && ctest --test-dir build

The tests of the synchronisation (`imapruntest`) start a Dovecot and an SMTP sink on the loopback interface
(`autotests/mailserver.py`, `autotests/smtpsink.py`); they need root and Dovecot and are skipped without.
`autotests/perf` measures the navigation of the application against a generated database.

Debian packages: `debian/build.sh` (`TUXLING=1` or `0`).

## License

GPL-3.0-or-later; build files BSD-3-Clause; the icon CC-BY-SA-4.0. Parts of this project were written with the help of an AI assistant.
