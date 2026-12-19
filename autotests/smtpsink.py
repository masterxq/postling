#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: GPL-3.0-or-later
"""Test server for sending: accepts every message and keeps it as a file.

smtpsink.py DIR [--port N] [--refuse TEXT]

Listens on 127.0.0.1:N (default 11025, no TLS), accepts the login of
anna@example.org / geheim1 (AUTH PLAIN and LOGIN) and writes every message to
DIR/<n>.eml, the envelope to DIR/<n>.env. With --refuse the message is
answered with "554 TEXT" instead.
"""
import argparse
import base64
import os
import socketserver

USER = "anna@example.org"
PASSWORD = "geheim1"
ARGS = None


class Handler(socketserver.StreamRequestHandler):
    def say(self, line):
        self.wfile.write(line.encode() + b"\r\n")
        self.wfile.flush()

    def handle(self):
        self.say("220 localhost ESMTP test")
        sender, recipients, authed = "", [], False
        while True:
            raw = self.rfile.readline()
            if not raw:
                return
            line = raw.decode("utf-8", "replace").rstrip("\r\n")
            verb = line.split(" ")[0].upper()
            if verb in ("EHLO", "HELO"):
                self.say("250-localhost")
                self.say("250-AUTH PLAIN LOGIN")
                self.say("250-8BITMIME")
                self.say("250 SIZE 52428800")
            elif verb == "AUTH":
                parts = line.split(" ")
                mech = parts[1].upper() if len(parts) > 1 else ""
                if mech == "PLAIN":
                    blob = parts[2] if len(parts) > 2 else None
                    if blob is None:
                        self.say("334 ")
                        blob = self.rfile.readline().decode().strip()
                    fields = base64.b64decode(blob).split(b"\0")
                    authed = fields[-2:] == [USER.encode(), PASSWORD.encode()]
                elif mech == "LOGIN":
                    self.say("334 VXNlcm5hbWU6")
                    user = base64.b64decode(self.rfile.readline().strip())
                    self.say("334 UGFzc3dvcmQ6")
                    password = base64.b64decode(self.rfile.readline().strip())
                    authed = (user, password) == (USER.encode(), PASSWORD.encode())
                self.say("235 2.7.0 ok" if authed else "535 5.7.8 authentication failed")
            elif verb == "MAIL":
                if not authed:
                    self.say("530 5.7.0 authentication required")
                    continue
                sender, recipients = line.split(":", 1)[1].strip(), []
                self.say("250 ok")
            elif verb == "RCPT":
                recipients.append(line.split(":", 1)[1].strip())
                self.say("250 ok")
            elif verb == "DATA":
                self.say("354 go on")
                data = b""
                while True:
                    part = self.rfile.readline()
                    if not part or part in (b".\r\n", b".\n"):
                        break
                    data += part[1:] if part.startswith(b"..") else part
                if ARGS.refuse:
                    self.say("554 " + ARGS.refuse)
                    continue
                n = len([f for f in os.listdir(ARGS.dir) if f.endswith(".eml")]) + 1
                with open(os.path.join(ARGS.dir, "%d.eml" % n), "wb") as f:
                    f.write(data)
                with open(os.path.join(ARGS.dir, "%d.env" % n), "w") as f:
                    f.write("from %s\n" % sender + "".join("to %s\n" % r for r in recipients))
                self.say("250 ok")
            elif verb == "RSET":
                sender, recipients = "", []
                self.say("250 ok")
            elif verb == "NOOP":
                self.say("250 ok")
            elif verb == "QUIT":
                self.say("221 bye")
                return
            else:
                self.say("502 not implemented")


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def main():
    global ARGS
    parser = argparse.ArgumentParser()
    parser.add_argument("dir")
    parser.add_argument("--port", type=int, default=11025)
    parser.add_argument("--refuse", default="")
    parser.add_argument("--listen", default="127.0.0.1")
    ARGS = parser.parse_args()
    os.makedirs(ARGS.dir, exist_ok=True)
    Server((ARGS.listen, ARGS.port), Handler).serve_forever()


if __name__ == "__main__":
    main()
