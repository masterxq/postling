// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.kirigamiaddons.formcard as FormCard
import io.github.masterxq.postling

// The settings of the application and of fetching mail.
FormCard.FormCardPage {
    id: page

    signal accountRequested(accountId: real, email: string, koaId: string)
    signal aboutRequested()

    title: i18nc("@title", "Settings")

    readonly property var swipeActions: [
        {text: i18nc("@item:inlistbox what a swipe does", "Nothing"), value: Config.SwipeNone},
        {text: i18nc("@item:inlistbox what a swipe does", "Mark as read or unread"), value: Config.SwipeToggleRead},
        {text: i18nc("@item:inlistbox what a swipe does", "Add or remove the star"), value: Config.SwipeToggleStar},
        {text: i18nc("@item:inlistbox what a swipe does", "Archive"), value: Config.SwipeArchive},
        {text: i18nc("@item:inlistbox what a swipe does", "Delete"), value: Config.SwipeDelete},
        {text: i18nc("@item:inlistbox what a swipe does", "Move to spam"), value: Config.SwipeSpam},
        {text: i18nc("@item:inlistbox what a swipe does", "Move…"), value: Config.SwipeMove},
        {text: i18nc("@item:inlistbox what a swipe does", "Select"), value: Config.SwipeSelect}
    ]
    function minutes(date: date): int {
        return date.getHours() * 60 + date.getMinutes();
    }
    function timeOf(minutes: int): date {
        const d = new Date();
        d.setHours(Math.floor(minutes / 60), minutes % 60, 0, 0);
        return d;
    }

    FormCard.FormHeader {
        title: i18nc("@title:group", "Accounts")
    }
    FormCard.FormCard {
        Repeater {
            model: Backend.accounts
            FormCard.FormButtonDelegate {
                required property var modelData
                icon.name: "mail-message"
                text: modelData.email
                description: modelData.error
                onClicked: page.accountRequested(modelData.id, modelData.email, modelData.koaId)
            }
        }
        FormCard.FormButtonDelegate {
            icon.name: "list-add"
            text: i18nc("@action:button", "Add an account")
            description: i18nc("@info", "Accounts are kept in the system's online accounts.")
            onClicked: Backend.requestAccount()
        }
    }

    FormCard.FormHeader {
        title: i18nc("@title:group", "Message list")
    }
    FormCard.FormCard {
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Show conversations as one entry")
            checked: Config.threaded
            onToggled: Config.threaded = checked
        }
        FormCard.FormComboBoxDelegate {
            text: i18nc("@label:listbox", "Lines of text shown")
            model: [0, 1, 2, 3, 4]
            currentIndex: Config.previewLines
            onActivated: Config.previewLines = currentIndex
        }
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Show pictures of the senders")
            checked: Config.showPictures
            onToggled: Config.showPictures = checked
        }
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Show stars")
            checked: Config.showStars
            onToggled: Config.showStars = checked
        }
        FormCard.FormComboBoxDelegate {
            text: i18nc("@label:listbox", "Swipe to the right")
            model: page.swipeActions
            textRole: "text"
            valueRole: "value"
            currentIndex: Config.swipeRight
            onActivated: Config.swipeRight = currentValue
        }
        FormCard.FormComboBoxDelegate {
            text: i18nc("@label:listbox", "Swipe to the left")
            model: page.swipeActions
            textRole: "text"
            valueRole: "value"
            currentIndex: Config.swipeLeft
            onActivated: Config.swipeLeft = currentValue
        }
    }

    FormCard.FormHeader {
        title: i18nc("@title:group", "Reading")
    }
    FormCard.FormCard {
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Mark a message as read when it is opened")
            checked: Config.markReadOnOpen
            onToggled: Config.markReadOnOpen = checked
        }
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Show messages as designed by the sender")
            description: i18nc("@info", "Otherwise only their text is shown.")
            checked: Config.preferHtml
            onToggled: Config.preferHtml = checked
        }
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Load pictures from the internet")
            description: i18nc("@info", "Senders can see that and when a message was opened. Off: a button in the message loads them.")
            checked: Config.remoteContent === Config.RemoteAlways
            onToggled: Config.remoteContent = checked ? Config.RemoteAlways : Config.RemoteNever
        }
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "After deleting, show the next message")
            description: i18nc("@info", "Otherwise the list.")
            checked: Config.nextAfterDelete
            onToggled: Config.nextAfterDelete = checked
        }
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Ask before deleting")
            checked: Config.confirmDelete
            onToggled: Config.confirmDelete = checked
        }
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Ask before moving to spam")
            checked: Config.confirmSpam
            onToggled: Config.confirmSpam = checked
        }
    }

    FormCard.FormHeader {
        title: i18nc("@title:group", "Writing")
    }
    FormCard.FormCard {
        FormCard.FormComboBoxDelegate {
            text: i18nc("@label:listbox", "In a reply, the text answered")
            model: [
                {text: i18nc("@item:inlistbox", "Below the reply"), value: Config.QuoteBelow},
                {text: i18nc("@item:inlistbox", "Above the reply"), value: Config.QuoteAbove},
                {text: i18nc("@item:inlistbox", "Is left out"), value: Config.QuoteNone}
            ]
            textRole: "text"
            valueRole: "value"
            currentIndex: Config.quoteStyle
            onActivated: Config.quoteStyle = currentValue
        }
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Ask before sending")
            checked: Config.confirmSend
            onToggled: Config.confirmSend = checked
        }
    }

    FormCard.FormHeader {
        title: i18nc("@title:group", "Fetching")
    }
    FormCard.FormCard {
        FormCard.FormTextDelegate {
            text: i18nc("@info", "Sender, subject and date of all messages are kept on the device. The text is fetched for recent messages; for older ones when they are opened.")
            textItem.wrapMode: Text.Wrap
        }
        FormCard.FormComboBoxDelegate {
            id: textDays
            readonly property var choices: [
                {text: i18nc("@item:inlistbox keep the text of messages of", "The last month"), value: 30},
                {text: i18nc("@item:inlistbox keep the text of messages of", "The last 3 months"), value: 90},
                {text: i18nc("@item:inlistbox keep the text of messages of", "The last 6 months"), value: 180},
                {text: i18nc("@item:inlistbox keep the text of messages of", "The last year"), value: 365},
                {text: i18nc("@item:inlistbox keep the text of messages of", "The last 3 years"), value: 1095},
                {text: i18nc("@item:inlistbox keep the text of", "All messages"), value: 0}
            ]
            text: i18nc("@label:listbox", "Keep the text of")
            model: choices
            textRole: "text"
            valueRole: "value"
            currentIndex: Math.max(0, choices.findIndex(c => c.value === Config.textDays))
            onActivated: Config.textDays = currentValue
        }
        FormCard.FormComboBoxDelegate {
            id: maxText
            readonly property var choices: [
                {text: i18nc("@item:inlistbox size limit", "32 KiB"), value: 32},
                {text: i18nc("@item:inlistbox size limit", "256 KiB"), value: 256},
                {text: i18nc("@item:inlistbox size limit", "1 MiB"), value: 1024},
                {text: i18nc("@item:inlistbox size limit", "5 MiB"), value: 5120}
            ]
            text: i18nc("@label:listbox", "Fetch texts up to")
            description: i18nc("@info", "Longer texts are fetched when the message is opened.")
            model: choices
            textRole: "text"
            valueRole: "value"
            currentIndex: Math.max(0, choices.findIndex(c => c.value === Config.maxTextKiB))
            onActivated: Config.maxTextKiB = currentValue
        }
        FormCard.FormComboBoxDelegate {
            id: cache
            readonly property var choices: [
                {text: i18nc("@item:inlistbox size limit", "100 MiB"), value: 100},
                {text: i18nc("@item:inlistbox size limit", "500 MiB"), value: 500},
                {text: i18nc("@item:inlistbox size limit", "1 GiB"), value: 1024},
                {text: i18nc("@item:inlistbox size limit", "4 GiB"), value: 4096}
            ]
            text: i18nc("@label:listbox", "Space for texts and attachments")
            description: i18nc("@info %1 is a size", "When it is used up, the oldest texts and attachments are removed from the device; new mail still arrives. In use: %1", Backend.storageText)
            model: choices
            textRole: "text"
            valueRole: "value"
            currentIndex: Math.max(0, choices.findIndex(c => c.value === Config.cacheMiB))
            onActivated: Config.cacheMiB = currentValue
        }
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Fetch less on connections paid by volume")
            description: i18nc("@info", "Only new messages and short texts, no catching up on old mail.")
            checked: Config.saveOnMetered
            onToggled: Config.saveOnMetered = checked
        }
    }

    FormCard.FormHeader {
        title: i18nc("@title:group", "Notifications")
    }
    FormCard.FormCard {
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Tell about new mail")
            checked: Config.notify
            onToggled: Config.notify = checked
        }
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Only for mail from my contacts")
            enabled: Config.notify
            checked: Config.notifyContactsOnly
            onToggled: Config.notifyContactsOnly = checked
        }
        FormCard.FormSwitchDelegate {
            text: i18nc("@option:check", "Quiet time")
            description: i18nc("@info", "In this time new mail is told about without sound.")
            enabled: Config.notify
            checked: Config.quietTime
            onToggled: Config.quietTime = checked
        }
        FormCard.FormDateTimeDelegate {
            text: i18nc("@label quiet time", "From")
            visible: Config.quietTime
            dateTimeDisplay: FormCard.FormDateTimeDelegate.DateTimeDisplay.Time
            // Set once: a binding would be written back by the control.
            property bool ready: false
            Component.onCompleted: {
                value = page.timeOf(Config.quietFrom);
                ready = true;
            }
            onValueChanged: {
                if (ready && page.minutes(value) !== Config.quietFrom) {
                    Config.quietFrom = page.minutes(value);
                }
            }
        }
        FormCard.FormDateTimeDelegate {
            text: i18nc("@label quiet time", "Until")
            visible: Config.quietTime
            dateTimeDisplay: FormCard.FormDateTimeDelegate.DateTimeDisplay.Time
            // Set once: a binding would be written back by the control.
            property bool ready: false
            Component.onCompleted: {
                value = page.timeOf(Config.quietTo);
                ready = true;
            }
            onValueChanged: {
                if (ready && page.minutes(value) !== Config.quietTo) {
                    Config.quietTo = page.minutes(value);
                }
            }
        }
    }

    FormCard.FormCard {
        Layout.topMargin: Kirigami.Units.largeSpacing
        FormCard.FormButtonDelegate {
            icon.name: "help-about"
            text: i18nc("@action:button", "About Postling")
            onClicked: page.aboutRequested()
        }
    }
}
