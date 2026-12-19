// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mime.h"
#include "schema.h"

#include <KMime/Message>

#include <QDateTime>
#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

using namespace Postling;

namespace
{

std::unique_ptr<KMime::Message> parse(const QByteArray &raw)
{
    auto m = std::make_unique<KMime::Message>();
    m->setContent(KMime::CRLFtoLF(raw));
    m->parse();
    return m;
}

Header headersOf(const QByteArray &raw)
{
    const auto m = parse(raw);
    Header h;
    h.uid = 99;
    h.flags = Seen;
    Mime::readHeaders(*m, &h);
    return h;
}

QStringList describe(const QList<Part> &parts)
{
    static const char *kinds[] = {"text", "html", "inline", "attachment"};
    QStringList result;
    for (const Part &p : parts) {
        result.append(QStringLiteral("%1 %2 %3 %4").arg(p.partId, p.type, QLatin1String(kinds[p.kind]), p.name).trimmed());
    }
    return result;
}

Mime::Outgoing outgoing()
{
    Mime::Outgoing out;
    out.fromName = QStringLiteral("Anna Example");
    out.fromAddress = QStringLiteral("anna@example.org");
    out.to = QStringLiteral("Bea <bea@example.org>, \"Müller, Jörg\" <joerg@example.net>");
    out.cc = QStringLiteral("dora@example.org");
    out.bcc = QStringLiteral("eve@example.org, Frank <frank@example.org>");
    out.replyTo = QStringLiteral("list@example.org");
    out.subject = QStringLiteral("Grüße – eine sehr lange Betreffzeile, die über die Grenze von achtundsiebzig Zeichen weit hinausgeht");
    out.text = QStringLiteral("Hallo Bea,\r\n\r\nviele Grüße\n> zitiert\nLine with trailing spaces   \n.\nFrom here");
    out.inReplyTo = QStringLiteral("lunch-2@example.org");
    out.references = {QStringLiteral("lunch-1@example.org"), QStringLiteral("lunch-2@example.org")};
    return out;
}

QList<Part> partsOf(const QByteArray &raw)
{
    const auto m = parse(raw);
    return Mime::partsOf(*m);
}

}

class MimeTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void readHeadersFull()
    {
        const Header h = headersOf(
            "From: =?UTF-8?Q?J=C3=B6rg_M=C3=BCller?= <joerg@example.net>\n"
            "To: Anna <anna@example.org>, bea@example.org,\n"
            " \"Carl, Jr.\" <carl@example.org>\n"
            "Cc: Dora <dora@example.org>\n"
            "Bcc: eve@example.org\n"
            "Reply-To: list@example.org\n"
            "Subject: =?UTF-8?B?R3LDvMOfZSBhdXMgWsO8cmljaA==?=\n"
            "  =?UTF-8?Q?_und_mehr?=\n"
            "Message-ID: <abc@example.org>\n"
            "In-Reply-To: <x@example.org> <y@example.org>\n"
            "References: <r1@example.org>\n"
            " <r2@example.org>\n"
            "Date: Sat, 19 Dec 2026 10:00:00 +0100\n"
            "List-Unsubscribe: <mailto:u@example.org>,\n"
            " <https://example.org/u>\n"
            "MIME-Version: 1.0\n"
            "Content-Type: text/plain; charset=utf-8\n"
            "\n"
            "Body\n");
        QCOMPARE(h.subject, QStringLiteral("Grüße aus Zürich und mehr"));
        QCOMPARE(h.senderName, QStringLiteral("Jörg Müller"));
        QCOMPARE(h.senderAddress, QStringLiteral("joerg@example.net"));
        QCOMPARE(h.recipients, QStringLiteral("Anna <anna@example.org>, bea@example.org, \"Carl, Jr.\" <carl@example.org>"));
        QCOMPARE(h.cc, QStringLiteral("Dora <dora@example.org>"));
        QCOMPARE(h.bcc, QStringLiteral("eve@example.org"));
        QCOMPARE(h.replyTo, QStringLiteral("list@example.org"));
        QCOMPARE(h.messageId, QStringLiteral("abc@example.org"));
        QCOMPARE(h.inReplyTo, QStringLiteral("y@example.org"));
        QCOMPARE(h.references, (QStringList{QStringLiteral("r1@example.org"), QStringLiteral("r2@example.org")}));
        QCOMPARE(h.date, 1797670800);
        QCOMPARE(h.listUnsubscribe, QStringLiteral("<mailto:u@example.org>, <https://example.org/u>"));
        // Not touched.
        QCOMPARE(h.uid, 99);
        QCOMPARE(h.flags, int(Seen));
        QVERIFY(h.parts.isEmpty());
    }

    void readHeadersMissing()
    {
        const Header h = headersOf("Subject: only this\n\nBody\n");
        QCOMPARE(h.subject, QStringLiteral("only this"));
        QVERIFY(h.senderName.isEmpty());
        QVERIFY(h.senderAddress.isEmpty());
        QVERIFY(h.recipients.isEmpty());
        QVERIFY(h.cc.isEmpty());
        QVERIFY(h.messageId.isEmpty());
        QVERIFY(h.inReplyTo.isEmpty());
        QVERIFY(h.references.isEmpty());
        QVERIFY(h.listUnsubscribe.isEmpty());
        QCOMPARE(h.date, 0);

        const Header empty = headersOf("\nBody only\n");
        QVERIFY(empty.subject.isEmpty());
    }

    void readHeadersOddValues()
    {
        const Header h = headersOf(
            "From: bea@example.org\n"
            "To: undisclosed-recipients:;\n"
            "Subject: =?ISO-8859-1?Q?Gr=FC=DFe?=\n"
            "Date: not a date at all\n"
            "\n");
        QVERIFY(h.senderName.isEmpty());
        QCOMPARE(h.senderAddress, QStringLiteral("bea@example.org"));
        QVERIFY(h.recipients.isEmpty());
        QCOMPARE(h.subject, QStringLiteral("Grüße"));
        QCOMPARE(h.date, 0);

        // Raw 8-bit UTF-8 in a header, as many mailers send it.
        const Header raw = headersOf("From: J\xc3\xb6rg <j@example.org>\nSubject: Gr\xc3\xbc\xc3\x9f" "e\n\n");
        QCOMPARE(raw.senderName, QStringLiteral("Jörg"));
        QCOMPARE(raw.subject, QStringLiteral("Grüße"));
    }

    void partsSingle_data()
    {
        QTest::addColumn<QByteArray>("raw");
        QTest::addColumn<QStringList>("expected");
        QTest::newRow("plain") << QByteArray("Content-Type: text/plain; charset=utf-8\n\nx\n") << QStringList{QStringLiteral("1 text/plain text")};
        QTest::newRow("html") << QByteArray("Content-Type: text/html\n\n<p>x</p>\n") << QStringList{QStringLiteral("1 text/html html")};
        QTest::newRow("no content type") << QByteArray("Subject: x\n\nx\n") << QStringList{QStringLiteral("1 text/plain text")};
        QTest::newRow("pdf only") << QByteArray("Content-Type: application/pdf; name=\"a.pdf\"\nContent-Transfer-Encoding: base64\n\nJVBERg==\n")
                                  << QStringList{QStringLiteral("1 application/pdf attachment a.pdf")};
    }

    void partsSingle()
    {
        QFETCH(QByteArray, raw);
        QFETCH(QStringList, expected);
        QCOMPARE(describe(partsOf(raw)), expected);
    }

    void partsNested()
    {
        const QList<Part> parts = partsOf(
            "MIME-Version: 1.0\n"
            "Content-Type: multipart/mixed; boundary=\"m\"\n"
            "\n"
            "--m\n"
            "Content-Type: multipart/alternative; boundary=\"a\"\n"
            "\n"
            "--a\n"
            "Content-Type: text/plain; charset=\"utf-8\"\n"
            "Content-Transfer-Encoding: QUOTED-PRINTABLE\n"
            "\n"
            "Gr=C3=BC=C3=9Fe\n"
            "--a\n"
            "Content-Type: multipart/related; boundary=\"r\"\n"
            "\n"
            "--r\n"
            "Content-Type: text/html; charset=utf-8\n"
            "\n"
            "<img src=\"cid:img1@example.org\">\n"
            "--r\n"
            "Content-Type: image/png\n"
            "Content-ID: <img1@example.org>\n"
            "Content-Transfer-Encoding: base64\n"
            "\n"
            "iVBORw0KGgo=\n"
            "--r--\n"
            "--a--\n"
            "--m\n"
            "Content-Type: application/pdf\n"
            "Content-Disposition: attachment; filename*=utf-8''Rechnung%20M%C3%A4rz.pdf\n"
            "Content-Transfer-Encoding: base64\n"
            "\n"
            "JVBERg==\n"
            "--m\n"
            "Content-Type: text/plain; charset=utf-8\n"
            "Content-Disposition: attachment; filename=\"notes.txt\"\n"
            "\n"
            "a text attachment\n"
            "--m\n"
            "Content-Type: message/rfc822\n"
            "\n"
            "Subject: forwarded\n"
            "\n"
            "inner\n"
            "--m--\n");
        QCOMPARE(describe(parts),
                 (QStringList{
                     QStringLiteral("1.1 text/plain text"),
                     QStringLiteral("1.2.1 text/html html"),
                     QStringLiteral("1.2.2 image/png inline"),
                     QStringLiteral("2 application/pdf attachment Rechnung März.pdf"),
                     QStringLiteral("3 text/plain attachment notes.txt"),
                     QStringLiteral("4 message/rfc822 attachment"),
                 }));
        QCOMPARE(parts.at(0).charset, QStringLiteral("utf-8"));
        QCOMPARE(parts.at(0).encoding, QStringLiteral("quoted-printable"));
        QCOMPARE(parts.at(2).contentId, QStringLiteral("img1@example.org"));
        QCOMPARE(parts.at(2).encoding, QStringLiteral("base64"));
        QVERIFY(parts.at(3).contentId.isEmpty());
    }

    void partsWhatIsShown()
    {
        // A text part with a name is an attachment; a second text part is
        // not the body; an image with a Content-ID outside multipart/related
        // is an attachment; an HTML file sent as attachment is not the body.
        const QList<Part> parts = partsOf(
            "Content-Type: multipart/mixed; boundary=\"m\"\n"
            "\n"
            "--m\n"
            "Content-Type: text/plain; name=\"log.txt\"\n"
            "\n"
            "log\n"
            "--m\n"
            "Content-Type: text/plain\n"
            "\n"
            "body\n"
            "--m\n"
            "Content-Type: text/plain\n"
            "Content-Disposition: inline\n"
            "\n"
            "footer\n"
            "--m\n"
            "Content-Type: text/html\n"
            "Content-Disposition: attachment; filename=\"page.html\"\n"
            "\n"
            "<p>x</p>\n"
            "--m\n"
            "Content-Type: image/jpeg\n"
            "Content-ID: <a@b>\n"
            "\n"
            "xx\n"
            "--m--\n");
        QCOMPARE(describe(parts),
                 (QStringList{
                     QStringLiteral("1 text/plain attachment log.txt"),
                     QStringLiteral("2 text/plain text"),
                     QStringLiteral("3 text/plain attachment"),
                     QStringLiteral("4 text/html attachment page.html"),
                     QStringLiteral("5 image/jpeg attachment"),
                 }));
    }

    void preview_data()
    {
        QTest::addColumn<QString>("plain");
        QTest::addColumn<QString>("expected");
        QTest::newRow("lines") << QStringLiteral("Hi Anna,\n\nare you   free?\n\nBea\n") << QStringLiteral("Hi Anna, are you free? Bea");
        QTest::newRow("quotes") << QStringLiteral("> are you free?\n>> earlier\n\nI am in.\n") << QStringLiteral("I am in.");
        QTest::newRow("only quotes") << QStringLiteral("> a\n> b\n") << QString();
        QTest::newRow("crlf") << QStringLiteral("one\r\ntwo\r\n") << QStringLiteral("one two");
        QTest::newRow("tabs") << QStringLiteral("\tindented\t text") << QStringLiteral("indented text");
        QTest::newRow("empty") << QString() << QString();
        QTest::newRow("style rules") << QStringLiteral("Your reward is waiting\nbody, table, td, a { -webkit-text-size-adjust: 100%; }\n.x { color: red }\nDear Anna")
                                     << QStringLiteral("Dear Anna");
        QTest::newRow("links") << QStringLiteral("Open the web view » https://example.org/a?b=c&d\nSee <http://example.org> now")
                               << QStringLiteral("Open the web view » See now");
        QTest::newRow("padding") << QStringLiteral("Offer\u200c \u034f \u200b\u00ad today") << QStringLiteral("Offer today");
        QTest::newRow("long") << QString(500, QLatin1Char('x')) << QString(200, QLatin1Char('x'));
        QTest::newRow("many lines") << QStringLiteral("words\n").repeated(300) << QStringLiteral("words ").repeated(34).left(200);
    }

    void preview()
    {
        QFETCH(QString, plain);
        QFETCH(QString, expected);
        QCOMPARE(Mime::preview(plain), expected);
    }

    void previewKeepsCharactersWhole()
    {
        const QString plain = QString(199, QLatin1Char('a')) + QStringLiteral("😀 and more");
        const QString p = Mime::preview(plain);
        QVERIFY(p.size() <= 200);
        QVERIFY(!p.back().isHighSurrogate());
    }

    void htmlToText_data()
    {
        QTest::addColumn<QString>("html");
        QTest::addColumn<QString>("expected"); // after simplified()
        QTest::newRow("document") << QStringLiteral(
            "<html><head><title>Title</title><style>p{color:red}</style></head><body><p>Hallo&nbsp;Anna,</p><p>viele <b>Gr&uuml;&szlig;e</b> aus Z&uuml;rich!</p></body></html>")
                                  << QStringLiteral("Hallo Anna, viele Grüße aus Zürich!");
        QTest::newRow("script and comment") << QStringLiteral("a<script type=\"x\">var x = '<p>';</script>b<!-- <p>hidden</p> -->c") << QStringLiteral("abc");
        QTest::newRow("entities") << QStringLiteral("&lt;tag&gt; &amp;amp; &quot;q&quot; &apos;s&apos; &#65;&#x42; &#128512; &euro;")
                                  << QStringLiteral("<tag> &amp; \"q\" 's' AB 😀 €");
        QTest::newRow("upper case hex") << QStringLiteral("&#X43;&#X44;") << QStringLiteral("CD");
        QTest::newRow("invisible") << QStringLiteral("a&#8203;b\u200Bc&zwnj;d&shy;e&#xFEFF;f\u034Fg") << QStringLiteral("abcdefg");
        QTest::newRow("upper case") << QStringLiteral("<P>one</P><BR>two<STYLE>x</STYLE>") << QStringLiteral("one two");
        QTest::newRow("unknown entity") << QStringLiteral("a&bogus;b") << QStringLiteral("a b");
        QTest::newRow("bad numbers") << QStringLiteral("a&#0;b&#x110000;c") << QStringLiteral("abc");
    }

    void htmlToText()
    {
        QFETCH(QString, html);
        QFETCH(QString, expected);
        QCOMPARE(Mime::htmlToText(html).simplified(), expected);
    }

    void htmlToTextLineBreaks()
    {
        const QString text = Mime::htmlToText(QStringLiteral("<div>one</div><div>two<br/>three</div><ul><li>four</li></ul><h1>five</h1>six"));
        QStringList lines;
        for (const QString &line : text.split(QLatin1Char('\n'))) {
            if (!line.trimmed().isEmpty()) {
                lines.append(line.trimmed());
            }
        }
        QCOMPARE(lines, (QStringList{QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three"), QStringLiteral("four"), QStringLiteral("five"),
                                     QStringLiteral("six")}));
    }

    void htmlToTextCommonEntities()
    {
        QCOMPARE(Mime::htmlToText(QStringLiteral("don&rsquo;t wait&hellip; &copy; 2026")), QStringLiteral("don’t wait… © 2026"));
    }

    void htmlToTextKeepsWordsWhole()
    {
        QCOMPARE(Mime::htmlToText(QStringLiteral("<p>Gr<b>ü</b>&szlig;e and <a href=\"x\">link</a>.</p>")).simplified(), QStringLiteral("Grüße and link."));
    }

    void buildRoundTrip()
    {
        Header h;
        const QByteArray raw = Mime::build(outgoing(), &h);
        // CRLF only, no line longer than SMTP allows.
        QVERIFY(!QString::fromLatin1(raw).contains(QRegularExpression(QStringLiteral("[^\r]\n"))));
        for (const QByteArray &line : raw.split('\n')) {
            QVERIFY2(line.size() <= 998, line.constData());
        }
        QCOMPARE(raw.count("MIME-Version: 1.0\r\n"), 1);

        QCOMPARE(h.subject, outgoing().subject);
        QCOMPARE(h.senderName, QStringLiteral("Anna Example"));
        QCOMPARE(h.senderAddress, QStringLiteral("anna@example.org"));
        QCOMPARE(h.recipients, QStringLiteral("Bea <bea@example.org>, \"Müller, Jörg\" <joerg@example.net>"));
        QCOMPARE(h.cc, QStringLiteral("dora@example.org"));
        QCOMPARE(h.bcc, QStringLiteral("eve@example.org, Frank <frank@example.org>"));
        QCOMPARE(h.replyTo, QStringLiteral("list@example.org"));
        QCOMPARE(h.inReplyTo, QStringLiteral("lunch-2@example.org"));
        QCOMPARE(h.references, (QStringList{QStringLiteral("lunch-1@example.org"), QStringLiteral("lunch-2@example.org")}));
        QVERIFY(h.messageId.endsWith(QLatin1String("@example.org")));
        QVERIFY(qAbs(h.date - QDateTime::currentSecsSinceEpoch()) < 60);
        QVERIFY(h.size > 0);

        // What a receiver reads.
        const auto m = parse(raw);
        Header again;
        Mime::readHeaders(*m, &again);
        QCOMPARE(again.subject, h.subject);
        QCOMPARE(again.messageId, h.messageId);
        QCOMPARE(describe(Mime::partsOf(*m)), QStringList{QStringLiteral("1 text/plain text")});
        QString text = m->decodedText();
        while (text.endsWith(QLatin1Char('\n'))) {
            text.chop(1);
        }
        QCOMPARE(text, QStringLiteral("Hallo Bea,\n\nviele Grüße\n> zitiert\nLine with trailing spaces   \n.\nFrom here"));

        // Every message gets its own Message-ID.
        Header other;
        Mime::build(outgoing(), &other);
        QVERIFY(other.messageId != h.messageId);
    }

    void buildWithAttachments()
    {
        QTemporaryDir dir;
        QByteArray pdf;
        for (int i = 0; i < 20 * 256; ++i) {
            pdf.append(char(i % 256));
        }
        const QString pdfPath = dir.filePath(QStringLiteral("x.pdf"));
        const QString txtPath = dir.filePath(QStringLiteral("notes.txt"));
        QFile f(pdfPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(pdf);
        f.close();
        QFile t(txtPath);
        QVERIFY(t.open(QIODevice::WriteOnly));
        t.write("line one\nline two\n");
        t.close();
        Mime::Outgoing out = outgoing();
        out.attachments = {{pdfPath, QStringLiteral("Rechnung März.pdf"), QStringLiteral("application/pdf")},
                           {txtPath, QStringLiteral("notes.txt"), QString()},
                           {dir.filePath(QStringLiteral("missing")), QStringLiteral("missing"), QString()}};
        const QByteArray raw = Mime::build(out, nullptr);
        const auto m = parse(raw);
        QCOMPARE(describe(Mime::partsOf(*m)),
                 (QStringList{QStringLiteral("1 text/plain text"), QStringLiteral("2 application/pdf attachment Rechnung März.pdf"),
                              QStringLiteral("3 text/plain attachment notes.txt")}));
        QCOMPARE(m->contents().size(), 3);
        QCOMPARE(m->contents().at(1)->decodedBody(), pdf);
        QCOMPARE(m->contents().at(2)->decodedBody(), QByteArray("line one\nline two\n"));
        QVERIFY(m->contents().at(0)->decodedText().startsWith(QLatin1String("Hallo Bea,")));
    }

    void buildKeepsLongConversationsShort()
    {
        Mime::Outgoing out = outgoing();
        out.references.clear();
        for (int i = 1; i <= 30; ++i) {
            out.references.append(QStringLiteral("r%1@example.org").arg(i));
        }
        out.inReplyTo = QStringLiteral("r30@example.org");
        Header h;
        Mime::build(out, &h);
        QCOMPARE(h.references.size(), 20);
        QCOMPARE(h.references.first(), QStringLiteral("r1@example.org"));
        QCOMPARE(h.references.last(), QStringLiteral("r30@example.org"));
        QCOMPARE(h.references.at(1), QStringLiteral("r12@example.org"));
        QCOMPARE(h.references.count(QStringLiteral("r30@example.org")), 1);
    }

    void envelopeAndWithoutBcc()
    {
        const QByteArray raw = Mime::build(outgoing(), nullptr);
        const Mime::Envelope e = Mime::envelope(raw);
        QCOMPARE(e.from, QStringLiteral("anna@example.org"));
        QCOMPARE(e.to, (QStringList{QStringLiteral("bea@example.org"), QStringLiteral("joerg@example.net")}));
        QCOMPARE(e.cc, QStringList{QStringLiteral("dora@example.org")});
        QCOMPARE(e.bcc, (QStringList{QStringLiteral("eve@example.org"), QStringLiteral("frank@example.org")}));

        const QByteArray sent = Mime::withoutBcc(raw);
        QVERIFY(!sent.toLower().contains("bcc:"));
        QVERIFY(!sent.contains("eve@example.org"));
        QVERIFY(!sent.contains("frank@example.org"));
        QVERIFY(sent.contains("dora@example.org"));
        QCOMPARE(sent.mid(sent.indexOf("\r\n\r\n")), raw.mid(raw.indexOf("\r\n\r\n")));
        QVERIFY(Mime::envelope(sent).bcc.isEmpty());
        QCOMPARE(Mime::envelope(sent).to, e.to);

        // Folded, in capitals; a Bcc line in the body stays.
        QCOMPARE(Mime::withoutBcc("From: a@b\r\nBCC: x@y,\r\n z@w\r\nTo: q@r\r\nSubject: s\r\n\r\nBody\r\nBcc: in the body\r\n"),
                 QByteArray("From: a@b\r\nTo: q@r\r\nSubject: s\r\n\r\nBody\r\nBcc: in the body\r\n"));
    }

    void buildOnlyBcc()
    {
        Mime::Outgoing out = outgoing();
        out.to.clear();
        out.cc.clear();
        const QByteArray raw = Mime::build(out, nullptr);
        const Mime::Envelope e = Mime::envelope(raw);
        QVERIFY(e.to.isEmpty());
        QCOMPARE(e.bcc.size(), 2);
        // An address list must not be empty (RFC 5322): no "To:" without one.
        QVERIFY2(!raw.contains("\r\nTo: \r\n") && !raw.contains("\r\nTo:\r\n"), raw.left(400).constData());
    }

    void flags()
    {
        QCOMPARE(Mime::flagsFromImap({"\\Seen", "\\FLAGGED", "\\answered", "$Forwarded", "\\Draft", "\\Deleted", "\\Recent", "$Junk", "NonJunk"}),
                 int(Seen | Flagged | Answered | Forwarded | Draft | Deleted));
        QCOMPARE(Mime::flagsFromImap({}), 0);
        QVERIFY(Mime::flagsToImap(0).isEmpty());
        QCOMPARE(Mime::flagsToImap(Seen | Flagged), (QList<QByteArray>{"\\Seen", "\\Flagged"}));
        for (int f = 0; f < 64; ++f) {
            QCOMPARE(Mime::flagsFromImap(Mime::flagsToImap(f)), f);
        }
    }
};

QTEST_GUILESS_MAIN(MimeTest)
#include "mimetest.moc"
