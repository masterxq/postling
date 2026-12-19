// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import io.github.masterxq.postling

// Asks for a folder of one account, as the target of a move.
Kirigami.Dialog {
    id: dialog

    // Row of the account whose folders are offered, and the folder left out.
    property real account: 0
    property real exclude: 0
    signal picked(folder: real)

    title: i18nc("@title:window", "Move to")
    preferredWidth: Kirigami.Units.gridUnit * 18
    preferredHeight: Kirigami.Units.gridUnit * 24
    standardButtons: Kirigami.Dialog.Cancel
    padding: 0

    ListView {
        id: list
        clip: true
        model: FolderModel {}

        delegate: QQC2.ItemDelegate {
            id: entry
            required property int kind
            required property real folderId
            required property real accountId
            required property string name
            required property string iconName
            required property int depth

            readonly property bool offered: kind === FolderModel.Folder && accountId === dialog.account && folderId !== dialog.exclude

            width: list.width
            visible: offered
            height: offered ? implicitHeight : 0
            leftPadding: Kirigami.Units.largeSpacing * 2 + depth * Kirigami.Units.gridUnit
            rightPadding: Kirigami.Units.largeSpacing * 2
            topPadding: Kirigami.Units.mediumSpacing
            bottomPadding: Kirigami.Units.mediumSpacing

            onClicked: {
                dialog.picked(folderId);
                dialog.close();
            }

            contentItem: RowLayout {
                spacing: Kirigami.Units.largeSpacing

                Kirigami.Icon {
                    source: entry.iconName
                    implicitWidth: Kirigami.Units.iconSizes.smallMedium
                    implicitHeight: Kirigami.Units.iconSizes.smallMedium
                }
                QQC2.Label {
                    Layout.fillWidth: true
                    text: entry.name
                    elide: Text.ElideRight
                }
            }
        }
    }
}
