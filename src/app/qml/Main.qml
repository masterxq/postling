// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls as QQC2
import org.kde.kirigami as Kirigami
// Brings the image provider for the pictures of contacts.
import org.kde.people as People
import org.kde.kirigamiaddons.formcard as FormCard
import io.github.masterxq.postling

Kirigami.ApplicationWindow {
    id: root

    // Row of the folder shown; 0 is "all inboxes", -1 nothing yet.
    property real currentFolder: -1

    title: i18nc("@title:window", "Postling")
    width: Kirigami.Units.gridUnit * 24
    height: Kirigami.Units.gridUnit * 44
    minimumWidth: Kirigami.Units.gridUnit * 15
    minimumHeight: Kirigami.Units.gridUnit * 20

    // The folder to start with, and again when the one shown went away.
    function pickFolder(): void {
        if (currentFolder === 0 && Backend.accountCount > 1) {
            return;
        }
        if (currentFolder > 0 && folderModel.folderName(currentFolder) !== "") {
            return;
        }
        currentFolder = Backend.accountCount > 1 ? 0 : (folderModel.firstInbox() || -1);
    }

    function openFolder(folder: real): void {
        currentFolder = folder;
        while (pageStack.depth > 1) {
            pageStack.pop();
        }
    }

    function openMessage(messageId: real, model: var): void {
        // A draft is opened to be written on.
        const role = Backend.messageFolderRole(messageId);
        if (role === 2 || role === 7) {
            compose("draft", messageId, "");
            return;
        }
        pageStack.push(messagePage, {messageId: messageId, listModel: model ?? null});
    }

    // From outside (a notification): the message alone above the list.
    function showMessage(messageId: real): void {
        while (pageStack.depth > 1) {
            pageStack.pop();
        }
        openMessage(messageId, null);
    }

    function openThread(thread: real, subject: string): void {
        pageStack.push(threadPage, {thread: thread, folderName: subject});
    }

    // mode: "new", "reply", "replyAll", "forward", "mailto", "draft"
    function compose(mode: string, messageId: real, argument: string): void {
        pageStack.push(composePage, {mode: mode, messageId: messageId, argument: argument, folder: Math.max(0, currentFolder)});
    }

    // For development (--screenshot): brings the window into a named state.
    function shotState(name: string): void {
        if (name === "drawer") {
            globalDrawer.open();
        } else if (name === "select") {
            pageStack.get(0).model.toggleSelected(pageStack.get(0).model.neighbour(0, 0));
            pageStack.get(0).model.selectAll();
        } else if (name === "compose") {
            compose("replyAll", 2, "");
        } else if (name === "settings") {
            pageStack.push(settingsPage);
        } else if (name === "search") {
            pageStack.get(0).searching = true;
        }
    }

    // While the application is in front, the user waits for mail: look
    // every two minutes, and when it comes to the front (not more often
    // than once a minute). In the background the service keeps its own pace.
    property double lastCheck: 0
    Timer {
        interval: 120000
        repeat: true
        triggeredOnStart: true
        running: root.active && Backend.accountCount > 0
        onTriggered: {
            if (Date.now() - root.lastCheck >= 60000) {
                root.lastCheck = Date.now();
                Backend.check();
            }
        }
    }

    // The contacts (pictures, suggestions) are read once the list is shown.
    Timer {
        interval: 500
        running: true
        onTriggered: Addresses.read()
    }

    FolderModel {
        id: folderModel
        onModelReset: root.pickFolder()
        Component.onCompleted: root.pickFolder()
    }

    pageStack.columnView.columnResizeMode: Kirigami.ColumnView.SingleColumn
    pageStack.globalToolBar.style: Kirigami.ApplicationHeaderStyle.ToolBar
    pageStack.globalToolBar.showNavigationButtons: Kirigami.ApplicationHeaderStyle.ShowBackButton

    globalDrawer: FolderDrawer {
        model: folderModel
        currentFolder: root.currentFolder
        onFolderPicked: folder => root.openFolder(folder)
        onSettingsRequested: root.pageStack.push(settingsPage)
    }

    pageStack.initialPage: MessageListPage {
        folder: root.currentFolder
        folderName: root.currentFolder === 0 ? i18nc("@title the inboxes of all accounts together", "All inboxes") : folderModel.folderName(root.currentFolder)
        accountName: root.currentFolder > 0 ? folderModel.folderAccount(root.currentFolder) : ""
        onMenuRequested: root.globalDrawer.open()
        onMessageRequested: (messageId, model) => root.openMessage(messageId, model)
        onThreadRequested: (thread, subject) => root.openThread(thread, subject)
        onComposeRequested: root.compose("new", 0, "")
    }

    Component {
        id: threadPage
        MessageListPage {
            onMessageRequested: (messageId, model) => root.openMessage(messageId, model)
        }
    }

    Component {
        id: settingsPage
        SettingsPage {
            onAccountRequested: (accountId, email, koaId) => root.pageStack.push(accountPage, {accountId: accountId, email: email, koaId: koaId})
            onAboutRequested: root.pageStack.push(aboutPage)
        }
    }
    Component {
        id: accountPage
        AccountPage {}
    }
    Component {
        id: aboutPage
        FormCard.AboutPage {}
    }

    Component {
        id: composePage
        ComposePage {
            onCloseRequested: root.pageStack.pop()
        }
    }

    Component {
        id: messagePage
        MessagePage {
            onComposeRequested: (mode, messageId, argument) => root.compose(mode, messageId, argument)
            onCloseRequested: root.pageStack.pop()
        }
    }
}
