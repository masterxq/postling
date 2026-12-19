// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import io.github.masterxq.postling
import io.github.masterxq.postling.html

// Brings the HTML view (a module of its own, with the web engine) into the
// reading page. Only loaded when a message is shown as designed.
Item {
    id: host

    required property Item page
    required property Message message
    readonly property alias view: body

    HtmlBody {
        id: body
        anchors.fill: parent
        document: host.message.htmlDocument
        base: host.message.htmlBase
        allowRemote: Config.remoteContent === Config.RemoteAlways
        onScrolledChanged: host.page.scrolledTo(scrolled)
        onLinkActivated: link => host.page.openLink(link)
    }
}
