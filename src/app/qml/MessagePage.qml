// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.kirigamiaddons.components as Components
import io.github.masterxq.postling

// One message to read: its head, which folds away when the text is scrolled,
// and the text.
Kirigami.Page {
    id: page

    property alias messageId: message.messageId
    // The list the message was opened from, for the step to the next one.
    property var listModel: null
    property bool showDetails: false
    property bool showSource: false
    property bool showAllAttachments: false
    // The head is folded to the subject while the text is scrolled down.
    property bool folded: false
    // Shown as designed by the sender (HTML), if the message has such a text.
    readonly property bool asHtml: Config.preferHtml && message.html !== ""
    // The view of the HTML text, once loaded
    property Item htmlView: null

    function scrolledTo(y: real): void {
        if (y > Kirigami.Units.gridUnit * 4) {
            folded = true;
        } else if (y <= 0) {
            folded = false;
        }
    }
    function openLink(link: url): void {
        const text = link.toString();
        if (text.startsWith("mailto:")) {
            page.composeRequested("mailto", 0, text);
        } else if (text.startsWith("http:") || text.startsWith("https:")) {
            Qt.openUrlExternally(link);
        }
    }

    // mode: "reply", "replyAll", "forward", "mailto"; argument: for mailto the address
    signal composeRequested(mode: string, messageId: real, argument: string)
    signal closeRequested()

    readonly property var one: [message.messageId]

    // After the message went away (deleted, moved): the next one or the list.
    function leave(act: var): void {
        const next = Config.nextAfterDelete && listModel ? (listModel.neighbour(message.messageId, 1) || listModel.neighbour(message.messageId, -1)) : 0;
        act();
        if (next) {
            page.showDetails = false;
            page.showSource = false;
            page.showAllAttachments = false;
            page.folded = false;
            message.messageId = next;
        } else {
            page.closeRequested();
        }
    }
    function remove(): void {
        if (Config.confirmDelete) {
            page.ask(i18ncp("@info", "Delete this message?", "Delete %1 messages?", 1), () => page.leave(() => Backend.remove(page.one)));
        } else {
            page.leave(() => Backend.remove(page.one));
        }
    }

    title: ""
    Kirigami.Theme.colorSet: Kirigami.Theme.View
    Kirigami.Theme.inherit: false
    leftPadding: 0
    rightPadding: 0
    topPadding: 0
    bottomPadding: 0
    readonly property real margin: Kirigami.Units.largeSpacing

    Message {
        id: message
        onMessageIdChanged: page.opened()
        onNotice: text => applicationWindow().showPassiveNotification(text)
        onExistsChanged: {}
    }
    function opened(): void {
        if (!message.exists) {
            return;
        }
        message.fetchText();
        if (message.unread && Config.markReadOnOpen) {
            Backend.markRead(page.one, true);
        }
    }
    Component.onCompleted: opened()

    actions: [
        Kirigami.Action {
            icon.name: "edit-delete"
            text: i18nc("@action:button", "Delete")
            displayHint: Kirigami.DisplayHint.IconOnly
            onTriggered: page.remove()
        },
        Kirigami.Action {
            icon.name: "archive-insert"
            text: i18nc("@action:button", "Archive")
            displayHint: Kirigami.DisplayHint.IconOnly
            visible: message.folderRole !== 4 && Backend.hasFolder(message.folder, 4)
            onTriggered: page.leave(() => Backend.archive(page.one))
        },
        Kirigami.Action {
            icon.name: "mail-mark-unread"
            text: i18nc("@action:button", "Mark as unread")
            displayHint: Kirigami.DisplayHint.IconOnly
            onTriggered: {
                Backend.markRead(page.one, false);
                page.closeRequested();
            }
        },
        // The rarer ones in a menu that is made when it is opened: every
        // action of a page costs the page stack a tool bar entry.
        Kirigami.Action {
            icon.name: "overflow-menu"
            text: i18nc("@action:button", "More")
            displayHint: Kirigami.DisplayHint.IconOnly
            onTriggered: moreMenu.createObject(page).popup()
        }
    ]

    footer: QQC2.ToolBar {
        visible: message.exists
        position: QQC2.ToolBar.Footer

        contentItem: RowLayout {
            spacing: 0

            QQC2.ToolButton {
                Layout.fillWidth: true
                icon.name: "mail-reply-sender"
                text: i18nc("@action:button", "Reply")
                display: QQC2.AbstractButton.TextUnderIcon
                onClicked: page.composeRequested("reply", message.messageId, "")
            }
            QQC2.ToolButton {
                Layout.fillWidth: true
                icon.name: "mail-reply-all"
                text: i18nc("@action:button", "Reply to all")
                display: QQC2.AbstractButton.TextUnderIcon
                onClicked: page.composeRequested("replyAll", message.messageId, "")
            }
            QQC2.ToolButton {
                Layout.fillWidth: true
                icon.name: "mail-forward"
                text: i18nc("@action:button", "Forward")
                display: QQC2.AbstractButton.TextUnderIcon
                onClicked: page.composeRequested("forward", message.messageId, "")
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // The head; folded, only the subject shows.
        Item {
            id: headBox
            Layout.fillWidth: true
            Layout.preferredHeight: page.folded ? subjectRow.height + page.margin * 2 : head.implicitHeight + page.margin * 2
            Layout.maximumHeight: page.height * 0.7
            clip: true
            Behavior on Layout.preferredHeight {
                NumberAnimation {
                    duration: Kirigami.Units.longDuration
                    easing.type: Easing.InOutQuad
                }
            }
            TapHandler {
                enabled: page.folded
                onTapped: page.folded = false
            }

            ColumnLayout {
                id: head
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: page.margin
                spacing: Kirigami.Units.largeSpacing

                // Subject and star
                RowLayout {
                    id: subjectRow
                    Layout.fillWidth: true
                    spacing: Kirigami.Units.largeSpacing

                    Kirigami.Heading {
                        Layout.fillWidth: true
                        level: 2
                        text: message.subject
                        wrapMode: Text.Wrap
                        maximumLineCount: page.folded ? 1 : 6
                        elide: Text.ElideRight
                    }
                    QQC2.ToolButton {
                        Layout.alignment: Qt.AlignTop
                        icon.name: message.starred ? "starred-symbolic" : "non-starred-symbolic"
                        icon.color: message.starred ? Kirigami.Theme.neutralTextColor : Kirigami.Theme.disabledTextColor
                        text: message.starred ? i18nc("@action:button", "Remove star") : i18nc("@action:button", "Add star")
                        display: QQC2.AbstractButton.IconOnly
                        onClicked: Backend.setStarred(page.one, !message.starred)
                    }
                }

                // Who wrote it, to whom, when; a tap shows all of it
                QQC2.ItemDelegate {
                    Layout.fillWidth: true
                    Layout.leftMargin: -page.margin
                    Layout.rightMargin: -page.margin
                    leftPadding: page.margin
                    rightPadding: page.margin
                    onClicked: page.showDetails = !page.showDetails

                    contentItem: RowLayout {
                        spacing: Kirigami.Units.largeSpacing

                        Components.Avatar {
                            Layout.alignment: Qt.AlignTop
                            implicitWidth: Kirigami.Units.iconSizes.large
                            implicitHeight: Kirigami.Units.iconSizes.large
                            name: message.senderName !== "" ? message.senderName : message.senderAddress
                            source: Addresses.revision >= 0 ? Addresses.picture(message.senderAddress) : ""
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0

                            QQC2.Label {
                                Layout.fillWidth: true
                                text: message.senderName !== "" ? message.senderName : message.senderAddress
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            QQC2.Label {
                                Layout.fillWidth: true
                                visible: page.showDetails && message.senderName !== ""
                                text: message.senderAddress
                                font: Kirigami.Theme.smallFont
                                opacity: 0.75
                                wrapMode: Text.WrapAnywhere
                            }
                            QQC2.Label {
                                Layout.fillWidth: true
                                visible: message.recipients !== ""
                                text: i18nc("@info recipients of a message", "to %1", message.recipients)
                                font: Kirigami.Theme.smallFont
                                opacity: 0.75
                                elide: Text.ElideRight
                                wrapMode: page.showDetails ? Text.Wrap : Text.NoWrap
                            }
                            QQC2.Label {
                                Layout.fillWidth: true
                                visible: message.cc !== "" && page.showDetails
                                text: i18nc("@info recipients of a copy of a message", "Cc %1", message.cc)
                                font: Kirigami.Theme.smallFont
                                opacity: 0.75
                                wrapMode: Text.Wrap
                            }
                            QQC2.Label {
                                Layout.fillWidth: true
                                visible: message.bcc !== "" && page.showDetails
                                text: i18nc("@info recipients of a blind copy of a message", "Bcc %1", message.bcc)
                                font: Kirigami.Theme.smallFont
                                opacity: 0.75
                                wrapMode: Text.Wrap
                            }
                            QQC2.Label {
                                Layout.fillWidth: true
                                visible: message.replyTo !== "" && page.showDetails
                                text: i18nc("@info address replies go to", "Reply to %1", message.replyTo)
                                font: Kirigami.Theme.smallFont
                                opacity: 0.75
                                wrapMode: Text.Wrap
                            }
                            QQC2.Label {
                                Layout.fillWidth: true
                                text: message.dateText
                                font: Kirigami.Theme.smallFont
                                opacity: 0.75
                                elide: Text.ElideRight
                            }
                        }
                        Kirigami.Icon {
                            Layout.alignment: Qt.AlignTop
                            source: page.showDetails ? "arrow-up" : "arrow-down"
                            implicitWidth: Kirigami.Units.iconSizes.small
                            implicitHeight: Kirigami.Units.iconSizes.small
                            opacity: 0.6
                        }
                    }
                }

                // The header lines as sent
                QQC2.Label {
                    Layout.fillWidth: true
                    visible: page.showSource
                    text: message.source !== "" ? message.source : i18nc("@info", "Fetching…")
                    textFormat: Text.PlainText
                    font.family: "monospace"
                    font.pointSize: Kirigami.Theme.smallFont.pointSize
                    wrapMode: Text.WrapAnywhere
                }

                // Attachments: a tap opens, the button saves
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: message.attachments.length > 0
                    spacing: Kirigami.Units.smallSpacing

                    Repeater {
                        model: page.showAllAttachments ? message.attachments : message.attachments.slice(0, 2)

                        QQC2.ItemDelegate {
                            id: attachment
                            required property var modelData

                            Layout.fillWidth: true
                            leftPadding: Kirigami.Units.largeSpacing
                            rightPadding: Kirigami.Units.smallSpacing
                            topPadding: Kirigami.Units.smallSpacing
                            bottomPadding: Kirigami.Units.smallSpacing
                            enabled: !modelData.busy
                            onClicked: message.openAttachment(modelData.partId)

                            background: Rectangle {
                                radius: Kirigami.Units.cornerRadius
                                color: attachment.down ? Qt.alpha(Kirigami.Theme.highlightColor, 0.2) : Qt.alpha(Kirigami.Theme.textColor, 0.06)
                                border.width: 1
                                border.color: Qt.alpha(Kirigami.Theme.textColor, 0.12)
                            }
                            contentItem: RowLayout {
                                spacing: Kirigami.Units.largeSpacing

                                Kirigami.Icon {
                                    source: attachment.modelData.iconName
                                    fallback: "mail-attachment"
                                    implicitWidth: Kirigami.Units.iconSizes.medium
                                    implicitHeight: Kirigami.Units.iconSizes.medium
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 0
                                    QQC2.Label {
                                        Layout.fillWidth: true
                                        text: attachment.modelData.name
                                        elide: Text.ElideMiddle
                                    }
                                    QQC2.Label {
                                        Layout.fillWidth: true
                                        text: attachment.modelData.sizeText
                                        font: Kirigami.Theme.smallFont
                                        opacity: 0.75
                                    }
                                }
                                QQC2.BusyIndicator {
                                    visible: attachment.modelData.busy
                                    running: visible
                                    implicitWidth: Kirigami.Units.iconSizes.smallMedium
                                    implicitHeight: Kirigami.Units.iconSizes.smallMedium
                                }
                                QQC2.ToolButton {
                                    visible: !attachment.modelData.busy
                                    icon.name: "document-save"
                                    text: i18nc("@action:button", "Save")
                                    display: QQC2.AbstractButton.IconOnly
                                    onClicked: message.saveAttachment(attachment.modelData.partId)
                                }
                            }
                        }
                    }
                }
                QQC2.ToolButton {
                    visible: message.attachments.length > 2
                    icon.name: page.showAllAttachments ? "arrow-up" : "arrow-down"
                    text: page.showAllAttachments ? i18nc("@action:button", "Show fewer")
                                                  : i18ncp("@action:button", "Show %1 more attachment", "Show %1 more attachments", message.attachments.length - 2)
                    onClicked: page.showAllAttachments = !page.showAllAttachments
                }
            }
        }

        Kirigami.Separator {
            Layout.fillWidth: true
        }

        // Pictures from the internet were held back
        Loader {
            Layout.fillWidth: true
            active: page.htmlView !== null && page.htmlView.blocked
            visible: active
            sourceComponent: Kirigami.InlineMessage {
                position: Kirigami.InlineMessage.Position.Header
                visible: true
                text: i18nc("@info", "Pictures from the internet were not loaded.")
                actions: Kirigami.Action {
                    icon.name: "view-preview"
                    text: i18nc("@action:button", "Load them")
                    onTriggered: page.htmlView.allowRemote = true
                }
            }
        }

        // The text
        Loader {
            Layout.fillWidth: true
            Layout.fillHeight: true
            sourceComponent: message.bodyState === 0 ? (message.loading ? fetching : missing)
                           : message.bodyState === 2 ? empty
                           : page.asHtml ? designed : plain
        }
    }

    Component {
        id: fetching
        Item {
            RowLayout {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: page.margin
                spacing: Kirigami.Units.largeSpacing

                QQC2.BusyIndicator {
                    running: true
                    implicitWidth: Kirigami.Units.iconSizes.smallMedium
                    implicitHeight: Kirigami.Units.iconSizes.smallMedium
                }
                QQC2.Label {
                    Layout.fillWidth: true
                    text: i18nc("@info", "Fetching the text…")
                    opacity: 0.75
                }
            }
        }
    }
    Component {
        id: missing
        Item {
            ColumnLayout {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: page.margin
                spacing: Kirigami.Units.largeSpacing

                QQC2.Label {
                    Layout.fillWidth: true
                    text: message.loadFailed ? i18nc("@info", "The text could not be fetched. Is the device online?")
                                             : i18nc("@info", "The text of this message is not on the device yet.")
                    opacity: 0.75
                    wrapMode: Text.Wrap
                }
                QQC2.Button {
                    icon.name: "view-refresh"
                    text: i18nc("@action:button", "Fetch the text")
                    onClicked: message.fetchText()
                }
            }
        }
    }
    Component {
        id: empty
        Item {
            QQC2.Label {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: page.margin
                text: i18nc("@info", "This message has no text.")
                opacity: 0.75
                wrapMode: Text.Wrap
            }
        }
    }
    Component {
        id: plain
        QQC2.ScrollView {
            id: scroll
            QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff
            contentWidth: availableWidth

            Flickable {
                contentWidth: scroll.availableWidth
                contentHeight: text.implicitHeight + page.margin * 2
                onContentYChanged: page.scrolledTo(contentY)

                Kirigami.SelectableLabel {
                    id: text
                    x: page.margin
                    y: page.margin
                    width: parent.width - page.margin * 2
                    text: message.plain
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                }
            }
        }
    }
    Component {
        id: designed
        // The web engine is a module of its own, loaded here for the first time.
        Loader {
            id: web
            asynchronous: true
            Component.onCompleted: setSource("qrc:/qt/qml/io/github/masterxq/postling/HtmlHost.qml", {page: page, message: message})
            onLoaded: page.htmlView = item.view
            Component.onDestruction: page.htmlView = null

            QQC2.BusyIndicator {
                anchors.centerIn: parent
                running: web.status === Loader.Loading
                visible: running
            }
        }
    }

    Component {
        id: moreMenu
        QQC2.Menu {
            onClosed: destroy()
            QQC2.MenuItem {
                icon.name: "folder-open"
                text: i18nc("@action:inmenu", "Move…")
                onTriggered: folderPicker.createObject(page, {account: Backend.folderAccount(message.folder), exclude: message.folder}).open()
            }
            QQC2.MenuItem {
                icon.name: "mail-mark-junk"
                text: i18nc("@action:inmenu", "Spam")
                visible: message.folderRole !== 5 && Backend.hasFolder(message.folder, 5)
                height: visible ? implicitHeight : 0
                onTriggered: {
                    if (Config.confirmSpam) {
                        page.ask(i18ncp("@info", "Move this message to spam?", "Move %1 messages to spam?", 1), () => page.leave(() => Backend.spam(page.one)));
                    } else {
                        page.leave(() => Backend.spam(page.one));
                    }
                }
            }
            QQC2.MenuItem {
                icon.name: "mail-mark-notjunk"
                text: i18nc("@action:inmenu", "Not spam")
                visible: message.folderRole === 5
                height: visible ? implicitHeight : 0
                onTriggered: page.leave(() => Backend.notSpam(page.one))
            }
            QQC2.MenuItem {
                icon.name: "mail-reply-all"
                text: i18nc("@action:inmenu", "Reply to all")
                onTriggered: page.composeRequested("replyAll", message.messageId, "")
            }
            QQC2.MenuItem {
                icon.name: "mail-forward"
                text: i18nc("@action:inmenu", "Forward")
                onTriggered: page.composeRequested("forward", message.messageId, "")
            }
            QQC2.MenuItem {
                icon.name: "news-unsubscribe"
                text: i18nc("@action:inmenu leave a mailing list", "Unsubscribe")
                visible: message.canUnsubscribe
                height: visible ? implicitHeight : 0
                onTriggered: {
                    const mail = message.unsubscribe();
                    if (mail !== "") {
                        page.composeRequested("mailto", 0, mail);
                    }
                }
            }
            QQC2.MenuItem {
                icon.name: "view-list-details"
                text: page.showSource ? i18nc("@action:inmenu", "Hide header lines") : i18nc("@action:inmenu", "Show header lines")
                onTriggered: {
                    page.showSource = !page.showSource;
                    if (page.showSource) {
                        message.showSource();
                    }
                }
            }
            QQC2.MenuItem {
                icon.name: "document-save"
                text: i18nc("@action:inmenu", "Save as file")
                onTriggered: message.saveSource()
            }
        }
    }

    // Dialogs are made when they are needed and go when they close.
    function ask(question: string, act: var): void {
        const dialog = confirm.createObject(page, {subtitle: question});
        dialog.accepted.connect(act);
        dialog.open();
    }
    Component {
        id: folderPicker
        FolderPicker {
            onPicked: folder => page.leave(() => Backend.moveTo(page.one, folder))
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
