// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.kirigamiaddons.formcard as FormCard
import io.github.masterxq.postling

// What Postling adds to a mail account of the system: the name shown to
// recipients, the signature, where answers go, and which folders are fetched.
FormCard.FormCardPage {
    id: page

    required property real accountId
    required property string email
    required property string koaId

    title: email

    FormCard.FormHeader {
        title: i18nc("@title:group", "Sender")
    }
    FormCard.FormCard {
        FormCard.FormTextFieldDelegate {
            label: i18nc("@label:textbox", "Name shown to recipients")
            text: Config.accountValue(page.koaId, "Name")
            onEditingFinished: Config.setAccountValue(page.koaId, "Name", text)
        }
        FormCard.FormTextFieldDelegate {
            label: i18nc("@label:textbox", "Answers go to (if not to this address)")
            inputMethodHints: Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase
            text: Config.accountValue(page.koaId, "ReplyTo")
            onEditingFinished: Config.setAccountValue(page.koaId, "ReplyTo", text)
        }
    }

    FormCard.FormHeader {
        title: i18nc("@title:group", "Signature")
    }
    FormCard.FormCard {
        FormCard.AbstractFormDelegate {
            background: null
            contentItem: QQC2.TextArea {
                id: signature
                placeholderText: i18nc("@info:placeholder", "Text added below every message")
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.PlainText
                text: Config.accountValue(page.koaId, "Signature")
                onEditingFinished: Config.setAccountValue(page.koaId, "Signature", text)
            }
        }
    }

    FormCard.FormHeader {
        title: i18nc("@title:group", "Folders fetched in the background")
    }
    FormCard.FormCard {
        Repeater {
            model: Backend.foldersOf(page.accountId)
            FormCard.FormSwitchDelegate {
                required property var modelData
                text: modelData.name
                description: modelData.notify ? i18nc("@info", "New mail in it is told about.") : ""
                checked: modelData.sync
                onToggled: Backend.setFolderSync(modelData.id, checked)
            }
        }
    }

    FormCard.FormCard {
        Layout.topMargin: Kirigami.Units.largeSpacing
        FormCard.FormButtonDelegate {
            icon.name: "configure"
            text: i18nc("@action:button", "Server and password")
            description: i18nc("@info", "Are kept in the system's online accounts.")
            onClicked: Backend.openAccountSettings()
        }
    }

    Component.onDestruction: Config.setAccountValue(page.koaId, "Signature", signature.text)
}
