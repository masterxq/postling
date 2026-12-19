// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.kirigamiaddons.components as Components
import io.github.masterxq.postling

// One message in a list: picture of the sender, then who wrote, about what,
// and how the text starts; date, attachment mark and star at the right. An
// unread message has a dot and stands out in weight. Swiping the row
// sideways does what the settings say; while messages are picked it picks.
QQC2.SwipeDelegate {
    id: delegate

    required property real messageId
    required property string subject
    required property string sender
    required property string senderAddress
    required property string preview
    required property string dateText
    required property bool unread
    required property bool starred
    required property bool answered
    required property bool forwarded
    required property int attachments
    required property real folderId
    required property string folderName
    required property real thread
    required property int threadCount
    required property bool selected

    // Rows are picked by a tap while a selection is going on.
    property bool selecting: false
    // The folder is named in the row (search over all folders, conversation).
    property bool showFolder: false

    // A tap on the picture, on the star, or anywhere else in the row. The
    // row tells them apart itself by where it was pressed: handlers of their
    // own on picture and star took the tap together with the row.
    signal pictureClicked()
    signal starClicked()
    signal rowClicked()
    // action: Config.SwipeAction
    signal swiped(action: int)

    function actionIcon(action: int): string {
        switch (action) {
        case Config.SwipeToggleRead: return delegate.unread ? "mail-mark-read" : "mail-mark-unread";
        case Config.SwipeToggleStar: return delegate.starred ? "non-starred-symbolic" : "starred-symbolic";
        case Config.SwipeArchive: return "archive-insert";
        case Config.SwipeDelete: return "edit-delete";
        case Config.SwipeSpam: return "mail-mark-junk";
        case Config.SwipeMove: return "folder-open";
        case Config.SwipeSelect: return delegate.selected ? "edit-select-none" : "checkbox";
        }
        return "";
    }
    function actionColor(action: int): color {
        switch (action) {
        case Config.SwipeDelete: return Kirigami.Theme.negativeBackgroundColor;
        case Config.SwipeSpam: return Kirigami.Theme.neutralBackgroundColor;
        case Config.SwipeArchive: return Kirigami.Theme.positiveBackgroundColor;
        }
        return Kirigami.Theme.activeBackgroundColor;
    }

    leftPadding: Kirigami.Units.largeSpacing
    rightPadding: Kirigami.Units.largeSpacing
    topPadding: Kirigami.Units.largeSpacing
    bottomPadding: Kirigami.Units.largeSpacing

    // What a swipe to this side does now
    readonly property int rightAction: selecting ? Config.SwipeSelect : Config.swipeRight
    readonly property int leftAction: selecting ? Config.SwipeSelect : Config.swipeLeft

    swipe.left: rightAction !== Config.SwipeNone ? swipeRightSide : null
    swipe.right: leftAction !== Config.SwipeNone ? swipeLeftSide : null
    swipe.onCompleted: {
        const action = swipe.position > 0 ? delegate.rightAction : delegate.leftAction;
        swipe.close();
        delegate.swiped(action);
    }
    // Let go before the end: the row slides back.
    swipe.transition: Transition {
        SmoothedAnimation {
            velocity: 3
            easing.type: Easing.InOutCubic
        }
    }
    // A row that is used again starts as a new one would.
    ListView.onReused: {
        swipe.close();
        opacity = 1;
    }
    onPressAndHold: delegate.pictureClicked()
    onClicked: {
        const margin = Kirigami.Units.largeSpacing;
        if (picture.visible && pressX <= picture.mapToItem(delegate, picture.width, 0).x + margin / 2) {
            delegate.pictureClicked();
            return;
        }
        if (starArea.visible && !delegate.selecting) {
            const corner = starArea.mapToItem(delegate, 0, 0);
            if (pressX >= corner.x - margin && pressY >= corner.y - margin && pressY <= corner.y + starArea.height + margin) {
                delegate.starClicked();
                return;
            }
        }
        delegate.rowClicked();
    }

    Component {
        id: swipeRightSide
        Rectangle {
            width: delegate.width
            height: delegate.height
            color: delegate.actionColor(delegate.rightAction)
            Kirigami.Icon {
                anchors.left: parent.left
                anchors.leftMargin: Kirigami.Units.gridUnit
                anchors.verticalCenter: parent.verticalCenter
                source: delegate.actionIcon(delegate.rightAction)
                implicitWidth: Kirigami.Units.iconSizes.smallMedium
                implicitHeight: Kirigami.Units.iconSizes.smallMedium
            }
        }
    }
    Component {
        id: swipeLeftSide
        Rectangle {
            width: delegate.width
            height: delegate.height
            color: delegate.actionColor(delegate.leftAction)
            Kirigami.Icon {
                anchors.right: parent.right
                anchors.rightMargin: Kirigami.Units.gridUnit
                anchors.verticalCenter: parent.verticalCenter
                source: delegate.actionIcon(delegate.leftAction)
                implicitWidth: Kirigami.Units.iconSizes.smallMedium
                implicitHeight: Kirigami.Units.iconSizes.smallMedium
            }
        }
    }

    background: Rectangle {
        color: delegate.selected ? Qt.alpha(Kirigami.Theme.highlightColor, 0.22)
             : delegate.down ? Qt.alpha(Kirigami.Theme.highlightColor, 0.15)
             : Kirigami.Theme.backgroundColor
        Behavior on color {
            ColorAnimation {
                duration: Kirigami.Units.shortDuration
            }
        }
    }

    contentItem: RowLayout {
        spacing: Kirigami.Units.largeSpacing

        // The picture of the sender; a tap on it picks the row.
        Item {
            id: picture
            Layout.alignment: Qt.AlignVCenter
            visible: Config.showPictures || delegate.selecting
            implicitWidth: Kirigami.Units.iconSizes.large
            implicitHeight: Kirigami.Units.iconSizes.large

            Components.Avatar {
                anchors.fill: parent
                visible: opacity > 0
                opacity: delegate.selected ? 0 : 1
                name: delegate.sender
                source: Config.showPictures && Addresses.revision >= 0 ? Addresses.picture(delegate.senderAddress) : ""
                sourceSize.width: width * Screen.devicePixelRatio
                sourceSize.height: height * Screen.devicePixelRatio
                Behavior on opacity {
                    NumberAnimation {
                        duration: Kirigami.Units.shortDuration
                    }
                }
            }
            // Picked: the picture turns into a check mark. Rows are made
            // without the parts they do not show (while scrolling every row
            // is made anew).
            Loader {
                anchors.fill: parent
                active: delegate.selecting
                sourceComponent: Rectangle {
                    visible: scale > 0
                    scale: delegate.selected ? 1 : 0
                    radius: width / 2
                    color: Kirigami.Theme.highlightColor
                    Behavior on scale {
                        NumberAnimation {
                            duration: Kirigami.Units.shortDuration
                            easing.type: Easing.OutBack
                        }
                    }
                    Kirigami.Icon {
                        anchors.centerIn: parent
                        source: "checkmark"
                        implicitWidth: Kirigami.Units.iconSizes.smallMedium
                        implicitHeight: Kirigami.Units.iconSizes.smallMedium
                        color: Kirigami.Theme.highlightedTextColor
                        isMask: true
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Math.round(Kirigami.Units.smallSpacing / 2)

            // Who wrote, and when
            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing

                Loader {
                    Layout.alignment: Qt.AlignVCenter
                    active: delegate.unread
                    visible: active
                    sourceComponent: Rectangle {
                        implicitWidth: Math.round(Kirigami.Units.gridUnit * 0.5)
                        implicitHeight: implicitWidth
                        radius: width / 2
                        color: Kirigami.Theme.highlightColor
                    }
                }
                QQC2.Label {
                    Layout.fillWidth: true
                    text: delegate.sender
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    font.weight: delegate.unread ? Font.Bold : Font.Normal
                }
                // How many messages the conversation has
                Loader {
                    active: delegate.threadCount > 1
                    visible: active
                    sourceComponent: QQC2.Label {
                        text: delegate.threadCount
                        font: Kirigami.Theme.smallFont
                        leftPadding: Kirigami.Units.smallSpacing
                        rightPadding: Kirigami.Units.smallSpacing
                        background: Rectangle {
                            radius: height / 2
                            color: Qt.alpha(Kirigami.Theme.textColor, 0.12)
                        }
                    }
                }
                Loader {
                    active: delegate.attachments > 0
                    visible: active
                    sourceComponent: Kirigami.Icon {
                        source: "mail-attachment"
                        implicitWidth: Kirigami.Units.iconSizes.small
                        implicitHeight: Kirigami.Units.iconSizes.small
                        opacity: 0.7
                    }
                }
                QQC2.Label {
                    text: delegate.dateText
                    font: Kirigami.Theme.smallFont
                    color: delegate.unread ? Kirigami.Theme.highlightColor : Kirigami.Theme.disabledTextColor
                }
            }

            // About what
            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing

                // What happened to the message already
                Loader {
                    active: delegate.answered || delegate.forwarded
                    visible: active
                    sourceComponent: Kirigami.Icon {
                        source: delegate.answered ? "mail-reply-sender" : "mail-forward"
                        implicitWidth: Kirigami.Units.iconSizes.small
                        implicitHeight: Kirigami.Units.iconSizes.small
                        opacity: 0.7
                    }
                }
                QQC2.Label {
                    Layout.fillWidth: true
                    text: delegate.subject
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    opacity: delegate.unread ? 1 : 0.8
                    font.weight: delegate.unread ? Font.DemiBold : Font.Normal
                }
                // The star; a tap on it sets or clears it.
                Item {
                    id: starArea
                    Layout.alignment: Qt.AlignVCenter | Qt.AlignRight
                    visible: Config.showStars
                    implicitWidth: Kirigami.Units.iconSizes.smallMedium
                    implicitHeight: Kirigami.Units.iconSizes.smallMedium

                    Kirigami.Icon {
                        id: star
                        anchors.fill: parent
                        source: delegate.starred ? "starred-symbolic" : "non-starred-symbolic"
                        color: delegate.starred ? Kirigami.Theme.neutralTextColor : Kirigami.Theme.disabledTextColor
                        opacity: delegate.starred ? 1 : 0.6
                        isMask: true
                    }
                    // A star that was just set pops.
                    SequentialAnimation {
                        id: pop
                        NumberAnimation { target: star; property: "scale"; to: 1.4; duration: Kirigami.Units.shortDuration; easing.type: Easing.OutQuad }
                        NumberAnimation { target: star; property: "scale"; to: 1; duration: Kirigami.Units.shortDuration; easing.type: Easing.InQuad }
                    }
                    Connections {
                        target: delegate
                        function onStarClicked(): void {
                            pop.restart();
                        }
                    }
                }
            }

            // How the text starts: quiet, so that names and subjects lead.
            Loader {
                Layout.fillWidth: true
                active: Config.previewLines > 0 && delegate.preview !== ""
                visible: active
                sourceComponent: QQC2.Label {
                    text: delegate.preview
                    textFormat: Text.PlainText
                    font: Kirigami.Theme.smallFont
                    wrapMode: Text.Wrap
                    maximumLineCount: Config.previewLines
                    elide: Text.ElideRight
                    opacity: 0.65
                }
            }

            Loader {
                Layout.fillWidth: true
                active: delegate.showFolder
                visible: active
                sourceComponent: QQC2.Label {
                    text: delegate.folderName
                    font: Kirigami.Theme.smallFont
                    color: Kirigami.Theme.disabledTextColor
                    elide: Text.ElideRight
                }
            }
        }
    }
}
