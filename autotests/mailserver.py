#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: GPL-3.0-or-later
"""Test server: a Dovecot with one account and a known set of messages.

mailserver.py DIR [--port N] [--bulk N] [--without CAP,...]

Writes a Dovecot configuration and the Maildir of the user anna@example.org
(password geheim1) below DIR, then starts Dovecot in the foreground on
127.0.0.1:N (default 11143, no TLS). Needs root, as Dovecot does. The
messages: see messages() below; --bulk adds N plain messages to INBOX, dated
one per hour into the past. --without takes IMAP capabilities out of what
the server announces (e.g. CONDSTORE,QRESYNC,MOVE,UIDPLUS), to test the ways
for servers without them.
"""
import argparse
import os
import pwd
import sys
import time
from datetime import datetime, timedelta, timezone
from email.message import EmailMessage
from email.utils import format_datetime, make_msgid

NOW = datetime.now(timezone.utc).replace(microsecond=0)
PNG = bytes.fromhex(
    "89504e470d0a1a0a0000000d4948445200000001000000010806000000"
    "1f15c4890000000d49444154789c6360f8cfc0f01f0005000201a5f64598"
    "0000000049454e44ae426082")


def base(subject, sender, to, age_hours, msgid=None, **extra):
    m = EmailMessage()
    m["From"] = sender
    if to:
        m["To"] = to
    m["Subject"] = subject
    m["Date"] = format_datetime(NOW - timedelta(hours=age_hours))
    m["Message-ID"] = msgid or make_msgid(domain="example.org")
    for k, v in extra.items():
        m[k.replace("_", "-")] = v
    return m


def messages():
    """(folder, flags, message) of the fixed set."""
    out = []
    # 1 plain text, unread
    m = base("Lunch on Friday?", "Bea Example <bea@example.org>", "anna@example.org", 1, "<lunch-1@example.org>")
    m.set_content("Hi Anna,\n\nare you free on Friday at noon?\n\nBea\n")
    out.append(("INBOX", "", m))
    # 2 reply in the same conversation, read, with Cc
    m = base("Re: Lunch on Friday?", "Carl Example <carl@example.org>", "anna@example.org, bea@example.org", 0.5,
             "<lunch-2@example.org>", In_Reply_To="<lunch-1@example.org>", References="<lunch-1@example.org>",
             Cc="Dora Example <dora@example.org>")
    m.set_content("> are you free on Friday at noon?\n\nI am in.\n")
    out.append(("INBOX", "S", m))
    # 3 plain and HTML, non-ASCII subject and sender, flagged
    m = base("Grüße aus Zürich – ganz herzlich", "Jörg Müller <joerg@example.net>", "anna@example.org", 5)
    m.set_content("Hallo Anna,\n\nviele Grüße aus Zürich!\n")
    m.add_alternative("<html><head><style>p{color:red}</style></head><body><p>Hallo Anna,</p>"
                      "<p>viele <b>Gr&uuml;&szlig;e</b> aus Z&uuml;rich!</p></body></html>", subtype="html")
    out.append(("INBOX", "F", m))
    # 4 HTML only newsletter with an unsubscribe header
    m = base("Your weekly digest", "News <news@lists.example.com>", "anna@example.org", 30,
             List_Unsubscribe="<https://lists.example.com/unsub?u=1>, <mailto:unsub@lists.example.com>")
    m.set_content("<html><body><h1>Digest</h1><p>Three new articles &amp; one video.</p></body></html>", subtype="html")
    out.append(("INBOX", "", m))
    # 5 text with a PDF attachment with a non-ASCII name
    m = base("Invoice 2026-117", "Billing <billing@example.com>", "anna@example.org", 50)
    m.set_content("Please find the invoice attached.\n")
    m.add_attachment(b"%PDF-1.4\n" + b"x" * 5000, maintype="application", subtype="pdf", filename="Rechnung März.pdf")
    out.append(("INBOX", "S", m))
    # 6 HTML with an inline image and an attached image
    m = base("Photos", "Bea Example <bea@example.org>", "anna@example.org", 80)
    m.set_content("See the photos.\n")
    m.add_alternative('<html><body><p>See the photos.</p><img src="cid:img1@example.org"></body></html>', subtype="html")
    m.get_payload()[1].add_related(PNG, maintype="image", subtype="png", cid="<img1@example.org>")
    m.add_attachment(PNG, maintype="image", subtype="png", filename="beach.png")
    out.append(("INBOX", "S", m))
    # 7 old message: beyond the usual text window
    m = base("Contract from last year", "Legal <legal@example.com>", "anna@example.org", 24 * 200)
    m.set_content("The contract we talked about.\n")
    out.append(("INBOX", "S", m))
    # 8 answered
    m = base("Question about the manual", "Emil Example <emil@example.org>", "anna@example.org", 100, "<manual-1@example.org>")
    m.set_content("Where do I find chapter 3?\n")
    out.append(("INBOX", "SR", m))
    # Sent: the answer to 8
    m = base("Re: Question about the manual", "Anna Example <anna@example.org>", "emil@example.org", 99,
             "<manual-2@example.org>", In_Reply_To="<manual-1@example.org>", References="<manual-1@example.org>")
    m.set_content("On page 40.\n")
    out.append(("Sent", "S", m))
    m = base("Draft of the speech", "Anna Example <anna@example.org>", "", 10)
    m.set_content("Dear all,\n")
    out.append(("Drafts", "SD", m))
    m = base("You won!", "Prize <prize@spam.example>", "anna@example.org", 3)
    m.set_content("Click here.\n")
    out.append(("Junk", "", m))
    m = base("Old offer", "Shop <shop@example.com>", "anna@example.org", 300)
    m.set_content("Deleted.\n")
    out.append(("Trash", "S", m))
    m = base("Minutes of the meeting", "Team <team@example.org>", "anna@example.org", 400)
    m.set_content("Attached to the wiki.\n")
    out.append(("Projects.Alpha", "S", m))
    return out


def write(maildir, folder, flags, message, n):
    d = maildir if folder == "INBOX" else os.path.join(maildir, "." + folder)
    for sub in ("cur", "new", "tmp"):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
    name = "%d.M%dP1.test:2,%s" % (int(time.time()), n, "".join(sorted(flags)))
    with open(os.path.join(d, "cur", name), "wb") as f:
        f.write(message.as_bytes().replace(b"\r\n", b"\n"))


CONF = """\
dovecot_config_version = 2.4.0
dovecot_storage_version = 2.4.0
base_dir = {dir}/run
state_dir = {dir}/state
log_path = {dir}/dovecot.log
protocols = imap
listen = {listen}
ssl = no
auth_allow_cleartext = yes
auth_mechanisms = plain login
mail_driver = maildir
mail_path = {dir}/mail/%{{user}}
mail_home = {dir}/home/%{{user}}
mailbox_list_layout = maildir++
first_valid_uid = 1
namespace inbox {{
  inbox = yes
  separator = .
  mailbox Drafts {{
    special_use = \\Drafts
    auto = subscribe
  }}
  mailbox Sent {{
    special_use = \\Sent
    auto = subscribe
  }}
  mailbox Junk {{
    special_use = \\Junk
    auto = subscribe
  }}
  mailbox Trash {{
    special_use = \\Trash
    auto = subscribe
  }}
  mailbox Projects.Alpha {{
    auto = subscribe
  }}
}}
passdb static {{
  password = geheim1
}}
userdb static {{
  fields {{
    uid = {uid}
    gid = {gid}
  }}
}}
service imap-login {{
  inet_listener imap {{
    port = {port}
  }}
  inet_listener imaps {{
    port = 0
  }}
}}
"""


def main():
    p = argparse.ArgumentParser()
    p.add_argument("dir")
    p.add_argument("--port", type=int, default=11143)
    p.add_argument("--bulk", type=int, default=0)
    p.add_argument("--without", default="")
    # For a test from another device: the address to listen on.
    p.add_argument("--listen", default="127.0.0.1")
    a = p.parse_args()
    root = os.path.abspath(a.dir)
    mail = pwd.getpwnam("mail")
    maildir = os.path.join(root, "mail", "anna@example.org")
    n = 0
    for folder, flags, message in messages():
        n += 1
        write(maildir, folder, flags, message, n)
    for i in range(a.bulk):
        n += 1
        m = base("Bulk message %d" % i, "Bulk <bulk%d@example.org>" % (i % 7), "anna@example.org", 1000 + i)
        m.set_content("Body of bulk message %d.\n" % i)
        write(maildir, "INBOX", "S", m, n)
    for sub in ("run", "state", "home"):
        os.makedirs(os.path.join(root, sub), exist_ok=True)
    for d, _, files in os.walk(os.path.join(root, "mail")):
        os.chown(d, mail.pw_uid, mail.pw_gid)
        for f in files:
            os.chown(os.path.join(d, f), mail.pw_uid, mail.pw_gid)
    os.chown(os.path.join(root, "home"), mail.pw_uid, mail.pw_gid)
    conf = os.path.join(root, "dovecot.conf")
    with open(conf, "w") as f:
        f.write(CONF.format(dir=root, port=a.port, listen=a.listen, uid=mail.pw_uid, gid=mail.pw_gid))
        caps = [c.strip().upper() for c in a.without.split(",") if c.strip()]
        if caps:
            f.write("imap_capability {\n%s}\n" % "".join("  %s = no\n" % c for c in caps))
    os.execvp("dovecot", ["dovecot", "-F", "-c", conf])


if __name__ == "__main__":
    sys.exit(main())
