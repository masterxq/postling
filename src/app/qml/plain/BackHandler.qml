// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick

// Without the system's back control (built without TUXLING) the states are
// taken back by the buttons of the pages and by Escape only; this keeps the
// pages the same for both builds.
Item {
    property bool active: false
    signal triggered()
}
