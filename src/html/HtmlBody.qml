// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtWebEngine
import io.github.masterxq.postling.html

// The text of a message as its sender designed it. No scripts, and nothing
// from the internet unless allowRemote is set. Loaded only when a message
// with such a text is shown.
WebEngineView {
    id: view

    // The HTML text and the folder its inline pictures are in
    property string document
    property url base
    property alias allowRemote: mail.allowRemote
    // The message wanted something from the internet and did not get it.
    readonly property alias blocked: mail.blocked
    // How far the text is scrolled down
    readonly property real scrolled: scrollPosition.y

    signal linkActivated(link: url)

    function show(): void {
        mail.reset();
        loadHtml(document, base);
    }

    MailView {
        id: mail
        onAllowRemoteChanged: view.show()
    }

    profile: mail.profile
    backgroundColor: "white"
    settings.javascriptEnabled: false
    settings.javascriptCanOpenWindows: false
    settings.pluginsEnabled: false
    settings.localStorageEnabled: false
    settings.hyperlinkAuditingEnabled: false
    settings.dnsPrefetchEnabled: false
    settings.webGLEnabled: false
    settings.accelerated2dCanvasEnabled: false
    settings.autoLoadIconsForPage: false
    settings.errorPageEnabled: false
    settings.pdfViewerEnabled: false
    // The page comes from a file: without this, pictures from the internet
    // would not load even when the user allowed them.
    settings.localContentCanAccessRemoteUrls: true
    settings.localContentCanAccessFileUrls: true

    onDocumentChanged: show()
    Component.onCompleted: show()

    onNavigationRequested: request => {
        if (request.navigationType === WebEngineNavigationRequest.LinkClickedNavigation) {
            request.reject();
            view.linkActivated(request.url);
        } else if (!request.isMainFrame) {
            // Frames inside a message would load other pages.
            request.reject();
        }
    }
    onNewWindowRequested: request => view.linkActivated(request.requestedUrl)
    onContextMenuRequested: request => request.accepted = true
    onFileDialogRequested: request => request.accepted = true
    onPermissionRequested: permission => permission.deny()
}
