// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

namespace Postling
{

// What the user set for the synchronisation (postlingrc, group Sync). The
// application writes it, the service reads it before every run.
struct Settings {
    // Texts of the last days are kept on the device; 0: of all messages.
    int textDays = 90;
    // ... of messages with at most this much text.
    int maxTextKiB = 256;
    // On a connection paid by volume: new messages only, short texts.
    bool saveOnMetered = true;
    // Space for texts and attachments of older messages, MiB.
    int cacheMiB = 500;

    static Settings read();
    void write() const;
};

}
