#!/bin/sh
# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The measurement inside the development container: offscreen, software
# rendering, the window at the size of a phone. Arguments as run.sh.
# APP defaults to /build/bin/postling, LIB to /build/perf-lib/libpostling-perf.so.
# Runs as root (the bus daemon needs a user in /etc/passwd); OWNER=uid:gid hands DIR back afterwards.
export QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QT_QUICK_CONTROLS_MOBILE=1 QT_SCALE_FACTOR=${SCALE:-2}
export QT_QUICK_CONTROLS_STYLE=org.kde.breeze XDG_CURRENT_DESKTOP=KDE LANG=${LANG:-de_DE.UTF-8}
export QTWEBENGINE_DISABLE_SANDBOX=1 QTWEBENGINE_CHROMIUM_FLAGS="--no-sandbox --disable-gpu"
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/tmp/perf-run}
mkdir -p "$XDG_RUNTIME_DIR" && chmod 700 "$XDG_RUNTIME_DIR"
export APP=${APP:-/build/bin/postling} LIB=${LIB:-/build/perf-lib/libpostling-perf.so}
mkdir -p "${DIR:-./perf-db}/config"
[ -f "${DIR:-./perf-db}/config/kdeglobals" ] || printf '[Icons]\nTheme=breeze\n' > "${DIR:-./perf-db}/config/kdeglobals"
rc=0
sh "$(dirname "$0")/run.sh" "$@" || rc=$?
[ -z "${OWNER:-}" ] || chown -R "$OWNER" "${DIR:-./perf-db}"
exit $rc
