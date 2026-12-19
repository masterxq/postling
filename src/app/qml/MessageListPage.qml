// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.kirigamiaddons.components as Components
import io.github.masterxq.postling

// The messages of a folder or of one conversation.
Kirigami.ScrollablePage {
    id: page

    // Row of the folder; 0: all inboxes, -1: none.
    property real folder: -1
    // Not 0: the messages of this conversation instead of a folder.
    property real thread: 0
    property string folderName
    property string accountName
    property bool searching: false
    // Only the unread messages are listed.
    property bool unreadOnly: false
    readonly property bool selecting: messages.selectedCount > 0
    readonly property alias model: messages
    // FolderRole of the folder shown
    readonly property int folderRole: folder > 0 ? Backend.folderRole(folder) : (folder === 0 ? 1 : 0)

    // What the list is searched for: the text of the search field once
    // typing paused. A single letter would match nearly every message.
    property string query: ""
    Timer {
        id: searchDelay
        interval: 300
        onTriggered: page.query = searchField.text.trim().length >= 2 ? searchField.text.trim() : ""
    }

    signal menuRequested()
    signal messageRequested(messageId: real, model: var)
    signal threadRequested(thread: real, subject: string)
    signal composeRequested()

    function endSearch(): void {
        searching = false;
        searchField.text = "";
        searchDelay.stop();
        query = "";
    }

    // One step back inside the page; false if there was none.
    function goBack(): bool {
        if (selecting) {
            messages.clearSelection();
            return true;
        }
        if (unreadOnly) {
            unreadOnly = false;
            return true;
        }
        if (searching) {
            endSearch();
            return true;
        }
        return false;
    }

    // What is done with a list of messages
    function remove(list: var): void {
        if (Config.confirmDelete) {
            page.ask(i18ncp("@info", "Delete this message?", "Delete %1 messages?", list.length), () => Backend.remove(list));
        } else {
            Backend.remove(list);
        }
    }
    function spam(list: var): void {
        if (Config.confirmSpam) {
            page.ask(i18ncp("@info", "Move this message to spam?", "Move %1 messages to spam?", list.length), () => Backend.spam(list));
        } else {
            Backend.spam(list);
        }
    }
    function moveAsk(list: var, fromFolder: real): void {
        folderPicker.createObject(page, {messages: list, account: Backend.folderAccount(fromFolder), exclude: fromFolder}).open();
    }
    function swipe(action: int, row: var): void {
        // While messages are picked, a swipe picks too.
        if (page.selecting) {
            messages.toggleSelected(row.messageId);
            return;
        }
        const list = messages.messagesOf(row.messageId);
        switch (action) {
        case Config.SwipeToggleRead:
            Backend.markRead(list, row.unread);
            break;
        case Config.SwipeToggleStar:
            Backend.setStarred(list, !row.starred);
            break;
        case Config.SwipeArchive:
            if (Backend.hasFolder(row.folderId, 4)) {
                Backend.archive(list);
            } else {
                applicationWindow().showPassiveNotification(i18nc("@info", "This account has no archive folder."));
            }
            break;
        case Config.SwipeDelete:
            page.remove(list);
            break;
        case Config.SwipeSpam:
            if (Backend.hasFolder(row.folderId, 5)) {
                page.spam(list);
            } else {
                applicationWindow().showPassiveNotification(i18nc("@info", "This account has no spam folder."));
            }
            break;
        case Config.SwipeMove:
            page.moveAsk(list, row.folderId);
            break;
        case Config.SwipeSelect:
            messages.toggleSelected(row.messageId);
            break;
        }
    }

    // The button of the page, Escape and the system's back control take
    // back a selection or a search before they leave the page.
    onBackRequested: event => {
        if (page.goBack()) {
            event.accepted = true;
        }
    }
    BackHandler {
        active: page.selecting || page.searching || page.unreadOnly
        onTriggered: page.goBack()
    }

    title: folderName
    supportsRefreshing: Backend.accountCount > 0 && !selecting
    onRefreshingChanged: {
        if (refreshing) {
            Backend.sync();
            refreshGuard.restart();
        }
    }
    // Trash and spam are not fetched in the background: look when opened.
    onFolderChanged: {
        messages.clearSelection();
        unreadOnly = false;
        if (folder > 0 && (folderRole === 5 || folderRole === 6)) {
            Backend.syncFolder(folder);
        }
    }
    // The service answers a look at the servers with its state; should it
    // not answer at all, the page must not spin forever.
    Timer {
        id: refreshGuard
        interval: 1500
        onTriggered: page.refreshing = Backend.syncing
    }
    Connections {
        target: Backend
        function onSyncingChanged(): void {
            if (!Backend.syncing) {
                page.refreshing = false;
            }
        }
    }

    titleDelegate: RowLayout {
        spacing: Kirigami.Units.smallSpacing
        // Room for three buttons at the right; a long name is cut short.
        Layout.maximumWidth: page.width - Kirigami.Units.gridUnit * 8.5

        QQC2.ToolButton {
            visible: page.selecting || page.thread === 0
            icon.name: page.selecting ? "dialog-close" : "application-menu"
            text: page.selecting ? i18nc("@action:button", "End selection") : i18nc("@action:button", "Folders")
            display: QQC2.AbstractButton.IconOnly
            onClicked: page.selecting ? messages.clearSelection() : page.menuRequested()
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 0

            Kirigami.Heading {
                Layout.fillWidth: true
                level: 2
                text: page.selecting ? messages.selectedCount
                    : page.folderName !== "" ? page.folderName : i18nc("@title", "Postling")
                elide: Text.ElideRight
            }
            QQC2.Label {
                Layout.fillWidth: true
                visible: text !== "" && !page.selecting
                text: page.accountName
                font: Kirigami.Theme.smallFont
                opacity: 0.75
                elide: Text.ElideMiddle
            }
        }
    }

    actions: [
        // While messages are picked
        Kirigami.Action {
            icon.name: "edit-delete"
            text: i18nc("@action:button", "Delete")
            displayHint: Kirigami.DisplayHint.IconOnly
            visible: page.selecting
            onTriggered: page.remove(messages.selectedMessages())
        },
        Kirigami.Action {
            icon.name: "archive-insert"
            text: i18nc("@action:button", "Archive")
            displayHint: Kirigami.DisplayHint.IconOnly
            visible: page.selecting && page.folder > 0 && page.folderRole !== 4 && Backend.hasFolder(page.folder, 4)
            onTriggered: Backend.archive(messages.selectedMessages())
        },
        Kirigami.Action {
            readonly property bool allRead: page.selecting && messages.selectionRead()
            icon.name: allRead ? "mail-mark-unread" : "mail-mark-read"
            text: allRead ? i18nc("@action:button", "Mark as unread") : i18nc("@action:button", "Mark as read")
            displayHint: Kirigami.DisplayHint.IconOnly
            visible: page.selecting
            onTriggered: {
                Backend.markRead(messages.selectedMessages(), !allRead);
                messages.clearSelection();
            }
        },
        Kirigami.Action {
            readonly property bool allStarred: page.selecting && messages.selectionStarred()
            icon.name: allStarred ? "non-starred-symbolic" : "starred-symbolic"
            text: allStarred ? i18nc("@action:inmenu", "Remove star") : i18nc("@action:inmenu", "Add star")
            displayHint: Kirigami.DisplayHint.AlwaysHide
            visible: page.selecting
            onTriggered: {
                Backend.setStarred(messages.selectedMessages(), !allStarred);
                messages.clearSelection();
            }
        },
        Kirigami.Action {
            icon.name: "folder-open"
            text: i18nc("@action:inmenu", "Move…")
            displayHint: Kirigami.DisplayHint.AlwaysHide
            visible: page.selecting && page.folder > 0
            onTriggered: page.moveAsk(messages.selectedMessages(), page.folder)
        },
        Kirigami.Action {
            icon.name: "mail-mark-junk"
            text: i18nc("@action:inmenu", "Spam")
            displayHint: Kirigami.DisplayHint.AlwaysHide
            visible: page.selecting && page.folder > 0 && page.folderRole !== 5 && Backend.hasFolder(page.folder, 5)
            onTriggered: page.spam(messages.selectedMessages())
        },
        Kirigami.Action {
            icon.name: "mail-mark-notjunk"
            text: i18nc("@action:inmenu", "Not spam")
            displayHint: Kirigami.DisplayHint.AlwaysHide
            visible: page.selecting && page.folderRole === 5
            onTriggered: Backend.notSpam(messages.selectedMessages())
        },
        Kirigami.Action {
            icon.name: "edit-select-all"
            text: i18nc("@action:inmenu", "Select all")
            displayHint: Kirigami.DisplayHint.AlwaysHide
            visible: page.selecting
            onTriggered: messages.selectAll()
        },
        // Otherwise
        Kirigami.Action {
            icon.name: "mail-unread"
            text: page.unreadOnly ? i18nc("@action:button", "Show all messages") : i18nc("@action:button", "Show unread only")
            displayHint: Kirigami.DisplayHint.IconOnly
            checkable: true
            checked: page.unreadOnly
            visible: !page.selecting && page.thread === 0 && Backend.accountCount > 0
            onTriggered: page.unreadOnly = !page.unreadOnly
        },
        Kirigami.Action {
            icon.name: "search"
            text: i18nc("@action:button", "Search")
            displayHint: Kirigami.DisplayHint.IconOnly
            checkable: true
            checked: page.searching
            visible: !page.selecting && page.thread === 0 && Backend.accountCount > 0
            onTriggered: {
                if (page.searching) {
                    page.endSearch();
                } else {
                    page.searching = true;
                }
            }
        },
        Kirigami.Action {
            icon.name: "view-sort"
            text: i18nc("@action:inmenu", "Sort by")
            displayHint: Kirigami.DisplayHint.AlwaysHide
            visible: !page.selecting && page.thread === 0 && Backend.accountCount > 0

            Kirigami.Action {
                text: i18nc("@item:inmenu sort messages by", "Date")
                checkable: true
                checked: Config.sort === MessageModel.ByDate
                onTriggered: Config.sort = MessageModel.ByDate
            }
            Kirigami.Action {
                text: i18nc("@item:inmenu sort messages by", "Unread first")
                checkable: true
                checked: Config.sort === MessageModel.ByUnread
                onTriggered: Config.sort = MessageModel.ByUnread
            }
            Kirigami.Action {
                text: i18nc("@item:inmenu sort messages by", "Starred first")
                checkable: true
                checked: Config.sort === MessageModel.ByStarred
                onTriggered: Config.sort = MessageModel.ByStarred
            }
            Kirigami.Action {
                text: i18nc("@item:inmenu sort messages by", "With attachments first")
                checkable: true
                checked: Config.sort === MessageModel.ByAttachments
                onTriggered: Config.sort = MessageModel.ByAttachments
            }
            Kirigami.Action {
                text: i18nc("@item:inmenu sort messages by", "Sender")
                checkable: true
                checked: Config.sort === MessageModel.BySender
                onTriggered: Config.sort = MessageModel.BySender
            }
            Kirigami.Action {
                text: i18nc("@item:inmenu sort messages by", "Subject")
                checkable: true
                checked: Config.sort === MessageModel.BySubject
                onTriggered: Config.sort = MessageModel.BySubject
            }
            Kirigami.Action {
                separator: true
            }
            Kirigami.Action {
                text: i18nc("@item:inmenu sort order", "Reverse order")
                checkable: true
                checked: Config.ascending
                onTriggered: Config.ascending = !Config.ascending
            }
        },
        Kirigami.Action {
            icon.name: "edit-select-all"
            text: i18nc("@action:inmenu", "Select all")
            displayHint: Kirigami.DisplayHint.AlwaysHide
            visible: !page.selecting && list.count > 0
            onTriggered: messages.selectAll()
        }
    ]

    header: QQC2.ToolBar {
        visible: height > 0
        height: page.searching ? implicitHeight : 0
        clip: true
        // The field takes the focus once it is there (a hidden field cannot),
        // and the keyboard comes with it.
        onVisibleChanged: {
            if (visible && page.searching) {
                searchField.forceActiveFocus();
                Qt.inputMethod.show();
            }
        }
        Behavior on height {
            NumberAnimation {
                duration: Kirigami.Units.shortDuration
                easing.type: Easing.OutCubic
            }
        }

        contentItem: Kirigami.SearchField {
            id: searchField
            // The list follows when typing pauses (searchDelay), or at once on Enter.
            autoAccept: false
            onTextChanged: searchDelay.restart()
            onAccepted: {
                searchDelay.stop();
                page.query = text.trim();
            }
            placeholderText: i18nc("@info:placeholder", "Search messages…")
            Keys.onEscapePressed: page.endSearch()
        }
    }

    ListView {
        id: list
        currentIndex: -1
        reuseItems: true
        // Being flicked towards older messages
        readonly property bool movingDown: moving && verticalVelocity > 0

        // Messages come and go without a jump.
        add: Transition {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Kirigami.Units.longDuration }
        }
        remove: Transition {
            NumberAnimation { property: "opacity"; to: 0; duration: Kirigami.Units.shortDuration }
        }
        displaced: Transition {
            NumberAnimation { properties: "y"; duration: Kirigami.Units.longDuration; easing.type: Easing.OutCubic }
            // A row caught halfway by another change is shown in full again.
            NumberAnimation { property: "opacity"; to: 1; duration: Kirigami.Units.shortDuration }
        }

        model: MessageModel {
            id: messages
            folder: page.folder
            thread: page.thread
            search: page.searching ? page.query : ""
            unreadOnly: page.unreadOnly
            searchEverywhere: page.folder === 0
            threaded: Config.threaded
            sort: Config.sort
            ascending: Config.ascending
        }

        delegate: MessageDelegate {
            id: row
            width: list.width
            selecting: page.selecting
            showFolder: page.thread !== 0 || (page.searching && page.folder === 0 && Backend.accountCount > 0 && searchField.text !== "")

            onRowClicked: {
                if (page.selecting) {
                    messages.toggleSelected(messageId);
                } else if (threadCount > 1) {
                    page.threadRequested(thread, subject);
                } else {
                    page.messageRequested(messageId, messages);
                }
            }
            onPictureClicked: messages.toggleSelected(messageId)
            onStarClicked: Backend.setStarred(messages.messagesOf(messageId), !starred)
            onSwiped: action => page.swipe(action, row)

            Kirigami.Separator {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: Kirigami.Units.largeSpacing * 2 + Kirigami.Units.iconSizes.large
                opacity: 0.5
            }
        }

        // The search looks at what is on the device; the server is asked
        // only when the user wants it.
        footer: Item {
            width: list.width
            visible: page.searching && searchField.text.trim() !== ""
            height: visible ? serverSearch.implicitHeight + Kirigami.Units.largeSpacing * 2 : 0

            QQC2.Button {
                id: serverSearch
                anchors.centerIn: parent
                enabled: !messages.searchingServer && !messages.serverAsked
                icon.name: "network-server"
                text: messages.searchingServer ? i18nc("@info", "Asking the server…")
                    : messages.serverAsked ? i18nc("@info", "The server was asked")
                    : i18nc("@action:button", "Also search on the server")
                onClicked: messages.searchServer()
            }
        }

        Kirigami.PlaceholderMessage {
            anchors.centerIn: parent
            width: parent.width - Kirigami.Units.gridUnit * 4
            visible: list.count === 0 && Backend.accountCount === 0
            icon.name: "mail-message"
            text: i18nc("@info", "No mail account yet")
            explanation: i18nc("@info", "Mail accounts are kept in the system's online accounts.")
            helpfulAction: Kirigami.Action {
                icon.name: "list-add"
                text: i18nc("@action:button", "Add account")
                onTriggered: Backend.requestAccount()
            }
        }
        Kirigami.PlaceholderMessage {
            anchors.centerIn: parent
            width: parent.width - Kirigami.Units.gridUnit * 4
            visible: list.count === 0 && Backend.accountCount > 0
            icon.name: page.searching ? "search" : "mail-folder-inbox"
            text: page.searching ? (searchField.text === "" ? i18nc("@info", "Search in subject, people and text")
                                                             : i18nc("@info", "Nothing found"))
                                 : page.unreadOnly ? i18nc("@info", "Nothing unread")
                                 : Backend.syncing ? i18nc("@info", "Fetching messages…") : i18nc("@info", "No messages")
        }
    }

    // Write a new message
    Components.FloatingButton {
        parent: page.overlay
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        margins: Kirigami.Units.largeSpacing
        // Out of the way while messages are picked or the list moves down.
        readonly property bool wanted: Backend.accountCount > 0 && !page.selecting && page.thread === 0 && !list.movingDown
        visible: scale > 0
        scale: wanted ? 1 : 0
        Behavior on scale {
            NumberAnimation {
                duration: Kirigami.Units.shortDuration
                easing.type: Easing.OutCubic
            }
        }
        radius: Infinity
        icon.name: "mail-message-new"
        text: i18nc("@action:button", "Write")
        onClicked: page.composeRequested()
    }

    // Dialogs are made when they are needed and go when they close.
    function ask(question: string, then: var): void {
        const dialog = confirm.createObject(page, {subtitle: question});
        dialog.accepted.connect(then);
        dialog.open();
    }
    Component {
        id: folderPicker
        FolderPicker {
            property var messages: []
            onPicked: folder => Backend.moveTo(messages, folder)
            onClosed: destroy()
        }
    }
    Component {
        id: confirm
        Kirigami.PromptDialog {
            title: i18nc("@title:window", "Postling")
            standardButtons: Kirigami.Dialog.Ok | Kirigami.Dialog.Cancel
            onClosed: destroy()
        }
    }
}
