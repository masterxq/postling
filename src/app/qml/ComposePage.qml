// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Dialogs as Dialogs
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import io.github.masterxq.postling

// A message being written.
Kirigami.ScrollablePage {
    id: page

    // How it starts: "new", "reply", "replyAll", "forward", "mailto", "draft"
    property string mode: "new"
    property real messageId: 0
    property string argument: ""
    // The folder shown when writing began, for the account to write from
    property real folder: 0
    property bool showCopies: false
    // Saving a draft on the way out: the page goes when it is saved.
    property bool leaving: false

    signal closeRequested()

    // Leaving: asks what to do with what was written. True if the page may go at once.
    function goBack(): bool {
        if (suggestions.visible) {
            suggestions.close();
            return true;
        }
        if (!composer.modified) {
            page.closeRequested();
            return true;
        }
        leaveDialog.createObject(page).open();
        return true;
    }
    function send(): void {
        const wrong = composer.check();
        if (wrong !== "") {
            applicationWindow().showPassiveNotification(i18nc("@info %1 is what the user wrote", "Not an address: %1", wrong));
            return;
        }
        if (composer.subject.trim() === "" || Config.confirmSend) {
            sendDialog.createObject(page, {subtitle: composer.subject.trim() === "" ? i18nc("@info", "Send the message without a subject?")
                                                                                    : i18nc("@info", "Send the message?")}).open();
            return;
        }
        composer.send();
    }

    // What was written is not lost by going back: ask first.
    onBackRequested: event => {
        if (composer.modified || suggestions.visible) {
            event.accepted = true;
            page.goBack();
        }
    }
    BackHandler {
        active: composer.modified || suggestions.visible
        onTriggered: page.goBack()
    }

    title: mode === "new" || mode === "mailto" ? i18nc("@title", "New message")
         : mode === "forward" ? i18nc("@title", "Forward")
         : mode === "draft" ? i18nc("@title", "Draft") : i18nc("@title", "Reply")
    Kirigami.Theme.colorSet: Kirigami.Theme.View
    Kirigami.Theme.inherit: false
    leftPadding: 0
    rightPadding: 0
    topPadding: 0
    bottomPadding: Kirigami.Units.largeSpacing

    Composer {
        id: composer
        onSent: {
            applicationWindow().showPassiveNotification(i18nc("@info", "The message is on its way."));
            page.closeRequested();
        }
        onSaved: {
            applicationWindow().showPassiveNotification(i18nc("@info", "Saved as a draft."));
            if (page.leaving) {
                page.closeRequested();
            }
        }
        onFailed: text => applicationWindow().showPassiveNotification(text)
        onStarted: {
            page.showCopies = composer.cc !== "" || composer.bcc !== "";
            body.cursorPosition = composer.cursorPosition;
            if (composer.to === "") {
                toField.forceActiveFocus();
            } else {
                body.forceActiveFocus();
            }
        }
    }
    Component.onCompleted: {
        switch (mode) {
        case "reply": composer.startReply(messageId, false); break;
        case "replyAll": composer.startReply(messageId, true); break;
        case "forward": composer.startForward(messageId); break;
        case "mailto": composer.startMailto(argument); break;
        case "draft": composer.startDraft(messageId); break;
        default: composer.startNew(folder);
        }
    }

    actions: [
        Kirigami.Action {
            icon.name: "mail-attachment"
            text: i18nc("@action:button", "Attach a file")
            displayHint: Kirigami.DisplayHint.IconOnly
            onTriggered: fileDialog.createObject(page).open()
        },
        Kirigami.Action {
            icon.name: "document-send"
            text: i18nc("@action:button", "Send")
            displayHint: Kirigami.DisplayHint.IconOnly
            enabled: composer.canSend
            onTriggered: page.send()
        },
        Kirigami.Action {
            icon.name: "document-save"
            text: i18nc("@action:inmenu", "Save as a draft")
            displayHint: Kirigami.DisplayHint.AlwaysHide
            enabled: !composer.busy
            onTriggered: composer.saveDraft()
        },
        Kirigami.Action {
            icon.name: "edit-delete"
            text: i18nc("@action:inmenu", "Discard")
            displayHint: Kirigami.DisplayHint.AlwaysHide
            onTriggered: {
                composer.discard();
                page.closeRequested();
            }
        }
    ]

    // One line of the head: a label in a fixed column, then the field.
    component HeadRow: RowLayout {
        property alias label: rowLabel.text
        Layout.fillWidth: true
        Layout.leftMargin: Kirigami.Units.largeSpacing
        Layout.rightMargin: Kirigami.Units.smallSpacing
        spacing: Kirigami.Units.smallSpacing

        QQC2.Label {
            id: rowLabel
            Layout.preferredWidth: labelMetrics.width
            opacity: 0.75
        }
    }
    component PlainField: QQC2.TextField {
        Layout.fillWidth: true
        background: null
        leftPadding: 0
        topPadding: Kirigami.Units.mediumSpacing
        bottomPadding: Kirigami.Units.mediumSpacing
    }
    // A field for addresses: proposes people while one is written.
    component AddressField: PlainField {
        id: field
        inputMethodHints: Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
        onTextEdited: suggestions.offer(field)
        onActiveFocusChanged: {
            if (!activeFocus && suggestions.field === field) {
                suggestions.close();
            }
        }
    }
    TextMetrics {
        id: labelMetrics
        // The widest of the labels, so that the fields start in one line
        text: [i18nc("@label:textbox", "From"), i18nc("@label:textbox", "To"), i18nc("@label:textbox", "Cc"), i18nc("@label:textbox", "Bcc")]
            .reduce((a, b) => a.length >= b.length ? a : b) + "  "
    }

    ColumnLayout {
        spacing: 0

        HeadRow {
            label: i18nc("@label:textbox", "From")
            visible: composer.accounts.length > 1

            QQC2.ComboBox {
                Layout.fillWidth: true
                flat: true
                model: composer.accounts
                textRole: "email"
                valueRole: "id"
                currentIndex: indexOfValue(composer.account)
                onActivated: composer.account = currentValue
            }
        }
        Kirigami.Separator {
            Layout.fillWidth: true
            visible: composer.accounts.length > 1
        }

        HeadRow {
            label: i18nc("@label:textbox", "To")

            AddressField {
                id: toField
                text: composer.to
                onTextChanged: composer.to = text
            }
            QQC2.ToolButton {
                icon.name: page.showCopies ? "arrow-up" : "arrow-down"
                text: i18nc("@action:button", "Copies")
                display: QQC2.AbstractButton.IconOnly
                onClicked: page.showCopies = !page.showCopies
            }
        }
        Kirigami.Separator {
            Layout.fillWidth: true
        }

        HeadRow {
            label: i18nc("@label:textbox", "Cc")
            visible: page.showCopies

            AddressField {
                text: composer.cc
                onTextChanged: composer.cc = text
            }
        }
        Kirigami.Separator {
            Layout.fillWidth: true
            visible: page.showCopies
        }
        HeadRow {
            label: i18nc("@label:textbox", "Bcc")
            visible: page.showCopies

            AddressField {
                text: composer.bcc
                onTextChanged: composer.bcc = text
            }
        }
        Kirigami.Separator {
            Layout.fillWidth: true
            visible: page.showCopies
        }

        PlainField {
            Layout.leftMargin: Kirigami.Units.largeSpacing
            Layout.rightMargin: Kirigami.Units.largeSpacing
            placeholderText: i18nc("@info:placeholder", "Subject")
            text: composer.subject
            onTextChanged: composer.subject = text
            font.weight: Font.DemiBold
        }
        Kirigami.Separator {
            Layout.fillWidth: true
        }

        // Attachments
        Flow {
            Layout.fillWidth: true
            Layout.margins: Kirigami.Units.largeSpacing
            Layout.bottomMargin: 0
            visible: composer.attachments.length > 0
            spacing: Kirigami.Units.smallSpacing

            Repeater {
                model: composer.attachments
                Kirigami.Chip {
                    required property var modelData
                    required property int index
                    icon.name: modelData.iconName
                    text: modelData.busy ? i18nc("@info an attachment being fetched, %1 its name", "%1 (fetching…)", modelData.name)
                                         : modelData.name + "  ·  " + modelData.sizeText
                    checkable: false
                    onRemoved: composer.removeAttachment(index)
                }
            }
        }

        QQC2.TextArea {
            id: body
            Layout.fillWidth: true
            Layout.minimumHeight: Kirigami.Units.gridUnit * 12
            background: null
            leftPadding: Kirigami.Units.largeSpacing
            rightPadding: Kirigami.Units.largeSpacing
            topPadding: Kirigami.Units.largeSpacing
            placeholderText: i18nc("@info:placeholder", "Message")
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.PlainText
            text: composer.text
            onTextChanged: composer.text = text
        }
    }

    // People proposed for the address being written
    QQC2.Popup {
        id: suggestions
        property Item field: null
        property var entries: []

        function offer(target: Item): void {
            field = target;
            entries = Addresses.suggest(Addresses.lastPart(target.text));
            if (entries.length > 0) {
                open();
            } else {
                close();
            }
        }

        parent: field
        y: field ? field.height : 0
        x: 0
        width: field ? Math.max(field.width, Kirigami.Units.gridUnit * 14) : 0
        padding: 1
        closePolicy: QQC2.Popup.CloseOnEscape | QQC2.Popup.CloseOnPressOutsideParent
        enter: Transition {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Kirigami.Units.shortDuration }
        }

        contentItem: ColumnLayout {
            spacing: 0
            Repeater {
                model: suggestions.entries
                QQC2.ItemDelegate {
                    id: suggestion
                    required property var modelData
                    Layout.fillWidth: true
                    onClicked: {
                        suggestions.field.text = Addresses.withLastPart(suggestions.field.text, modelData.entry);
                        suggestions.field.cursorPosition = suggestions.field.text.length;
                        suggestions.close();
                    }
                    contentItem: ColumnLayout {
                        spacing: 0
                        QQC2.Label {
                            Layout.fillWidth: true
                            text: suggestion.modelData.name !== "" ? suggestion.modelData.name : suggestion.modelData.address
                            elide: Text.ElideRight
                        }
                        QQC2.Label {
                            Layout.fillWidth: true
                            visible: suggestion.modelData.name !== ""
                            text: suggestion.modelData.address
                            font: Kirigami.Theme.smallFont
                            opacity: 0.75
                            elide: Text.ElideMiddle
                        }
                    }
                }
            }
        }
    }

    // Dialogs are made when they are needed and go when they close.
    Component {
        id: fileDialog
        Dialogs.FileDialog {
            title: i18nc("@title:window", "Attach files")
            fileMode: Dialogs.FileDialog.OpenFiles
            onAccepted: {
                for (const file of selectedFiles) {
                    composer.addFile(file);
                }
            }
            onVisibleChanged: if (!visible) destroy()
        }
    }

    Component {
        id: sendDialog
        Kirigami.PromptDialog {
            title: i18nc("@title:window", "Send")
            standardButtons: Kirigami.Dialog.Ok | Kirigami.Dialog.Cancel
            onAccepted: composer.send()
            onClosed: destroy()
        }
    }

    Component {
        id: leaveDialog
        Kirigami.PromptDialog {
            id: leave
            title: i18nc("@title:window", "Message not sent")
            subtitle: i18nc("@info", "Keep what you wrote as a draft?")
            standardButtons: Kirigami.Dialog.NoButton
            onClosed: destroy()
            customFooterActions: [
                Kirigami.Action {
                    icon.name: "document-save"
                    text: i18nc("@action:button", "Save draft")
                    enabled: !composer.busy
                    onTriggered: {
                        page.leaving = true;
                        leave.close();
                        composer.saveDraft();
                    }
                },
                Kirigami.Action {
                    icon.name: "edit-delete"
                    text: i18nc("@action:button", "Discard")
                    onTriggered: {
                        leave.close();
                        composer.discard();
                        page.closeRequested();
                    }
                }
            ]
        }
    }
}
