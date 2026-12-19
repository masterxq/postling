// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import io.github.masterxq.postling

// The side drawer: all inboxes, then every account with its folders.
Kirigami.OverlayDrawer {
    id: drawer

    required property FolderModel model
    required property real currentFolder
    signal folderPicked(folder: real)
    signal settingsRequested()

    edge: Qt.application.layoutDirection === Qt.RightToLeft ? Qt.RightEdge : Qt.LeftEdge
    modal: true
    handleVisible: false
    width: Math.min(Kirigami.Units.gridUnit * 18, applicationWindow().width * 0.86)
    leftPadding: 0
    rightPadding: 0
    topPadding: 0
    bottomPadding: 0

    Kirigami.Theme.colorSet: Kirigami.Theme.View
    Kirigami.Theme.inherit: false

    contentItem: ColumnLayout {
        spacing: 0

      QQC2.ScrollView {
        Layout.fillWidth: true
        Layout.fillHeight: true
        QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff

        ListView {
            id: list
            model: drawer.model
            topMargin: Kirigami.Units.smallSpacing
            bottomMargin: Kirigami.Units.largeSpacing
            boundsBehavior: Flickable.StopAtBounds

            delegate: Loader {
                id: row
                required property int kind
                required property real folderId
                required property string name
                required property string iconName
                required property int unread
                required property int depth
                required property bool syncing
                required property string error
                required property int index

                width: list.width
                sourceComponent: kind === FolderModel.Account ? accountHeading : folderEntry

                Component {
                    id: accountHeading

                    // An account: a coloured bar, its address, and what is wrong with it if something is.
                    Item {
                        implicitHeight: heading.implicitHeight + Kirigami.Units.largeSpacing * 2 + (row.index > 0 ? Kirigami.Units.largeSpacing : 0)

                        Kirigami.Separator {
                            visible: row.index > 0
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.topMargin: Kirigami.Units.smallSpacing
                        }
                        RowLayout {
                            id: heading
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.leftMargin: Kirigami.Units.largeSpacing
                            anchors.rightMargin: Kirigami.Units.largeSpacing
                            anchors.bottomMargin: Kirigami.Units.largeSpacing
                            spacing: Kirigami.Units.largeSpacing

                            Rectangle {
                                Layout.fillHeight: true
                                implicitWidth: Math.round(Kirigami.Units.smallSpacing * 0.75)
                                radius: width / 2
                                color: row.error !== "" ? Kirigami.Theme.negativeTextColor : Kirigami.Theme.highlightColor
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 0
                                QQC2.Label {
                                    Layout.fillWidth: true
                                    text: row.name
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideMiddle
                                }
                                QQC2.Label {
                                    Layout.fillWidth: true
                                    visible: row.error !== ""
                                    text: row.error
                                    color: Kirigami.Theme.negativeTextColor
                                    font: Kirigami.Theme.smallFont
                                    wrapMode: Text.Wrap
                                }
                            }
                            QQC2.BusyIndicator {
                                visible: row.syncing
                                running: visible
                                implicitWidth: Kirigami.Units.iconSizes.small
                                implicitHeight: Kirigami.Units.iconSizes.small
                            }
                        }
                    }
                }

                Component {
                    id: folderEntry

                    QQC2.ItemDelegate {
                        id: entry
                        readonly property bool current: row.folderId === drawer.currentFolder

                        leftInset: Kirigami.Units.smallSpacing
                        rightInset: Kirigami.Units.smallSpacing
                        leftPadding: Kirigami.Units.largeSpacing + Kirigami.Units.smallSpacing + row.depth * Kirigami.Units.gridUnit
                        rightPadding: Kirigami.Units.largeSpacing + Kirigami.Units.smallSpacing
                        topPadding: Kirigami.Units.mediumSpacing
                        bottomPadding: Kirigami.Units.mediumSpacing
                        highlighted: current

                        onClicked: {
                            drawer.folderPicked(row.folderId);
                            drawer.close();
                        }

                        background: Rectangle {
                            radius: Kirigami.Units.cornerRadius
                            color: entry.current ? Kirigami.Theme.highlightColor
                                 : entry.down ? Qt.alpha(Kirigami.Theme.highlightColor, 0.3)
                                 : entry.hovered ? Qt.alpha(Kirigami.Theme.highlightColor, 0.12) : "transparent"
                        }
                        contentItem: RowLayout {
                            spacing: Kirigami.Units.largeSpacing

                            Kirigami.Icon {
                                source: row.iconName
                                implicitWidth: Kirigami.Units.iconSizes.smallMedium
                                implicitHeight: Kirigami.Units.iconSizes.smallMedium
                                selected: entry.current
                            }
                            QQC2.Label {
                                Layout.fillWidth: true
                                text: row.name
                                elide: Text.ElideRight
                                color: entry.current ? Kirigami.Theme.highlightedTextColor : Kirigami.Theme.textColor
                                font.weight: row.unread > 0 ? Font.DemiBold : Font.Normal
                            }
                            QQC2.Label {
                                visible: row.unread > 0
                                text: row.unread
                                color: entry.current ? Kirigami.Theme.highlightedTextColor : Kirigami.Theme.textColor
                                font.weight: Font.DemiBold
                            }
                        }
                    }
                }
            }
        }
      }

        Kirigami.Separator {
            Layout.fillWidth: true
        }
        QQC2.ItemDelegate {
            Layout.fillWidth: true
            leftPadding: Kirigami.Units.largeSpacing * 2
            rightPadding: Kirigami.Units.largeSpacing * 2
            topPadding: Kirigami.Units.largeSpacing
            bottomPadding: Kirigami.Units.largeSpacing
            icon.name: "configure"
            text: i18nc("@action:button", "Settings")
            onClicked: {
                drawer.close();
                drawer.settingsRequested();
            }
        }
    }
}
