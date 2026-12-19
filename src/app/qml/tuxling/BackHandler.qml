// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import org.kde.kirigami as Kirigami

// A state of the application that the system's back control takes back (a
// selection, a search, a message being written). Put it inside the item that
// shows the state: it takes part only while that is visible, and goes before
// the page row around it.
Item {
    id: handler

    // Whether back takes the state back now.
    property bool active: false
    signal triggered()

    Kirigami.BackNavigation.enabled: handler.active
    Kirigami.BackNavigation.onTriggered: handler.triggered()
}
