#!/bin/sh
# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Measures the navigation of Postling against a database made by gendb.py.
#   run.sh [all|cold|steps]
# APP   the application (default /usr/bin/postling)
# LIB   libpostling-perf.so (default: next to this script, or build/)
# DIR   output of gendb.py --out (default ./perf-db); results go to DIR/perf-results.tsv
# RUNS  processes for the cold measurement (default 5), REPS repetitions per step (default 7)
# ONLY  step groups of the steps run: folder,drawer,message,thread,search,select,compose,settings,picker,sync,scroll
# SESSION_ENV=1  take the display and the environment of the running plasmashell (when started over ssh)
# MODE parts: what single parts of the pages cost (outside the page stack)
# Each run gets a session bus of its own; the application never reaches the real service or database.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
APP=${APP:-/usr/bin/postling}
LIB=${LIB:-}
[ -n "$LIB" ] || for c in "$HERE/libpostling-perf.so" "$HERE/build/libpostling-perf.so"; do [ -f "$c" ] && LIB=$c && break; done
DIR=$(cd "${DIR:-./perf-db}" && pwd)
RUNS=${RUNS:-5}
MODE=${1:-all}
[ -f "$LIB" ] || { echo "run.sh: libpostling-perf.so not found (LIB=)" >&2; exit 1; }
[ -f "$DIR/data/postling/mail.db" ] || { echo "run.sh: no database in $DIR (gendb.py --out $DIR)" >&2; exit 1; }
command -v dbus-run-session > /dev/null || { echo "run.sh: dbus-run-session missing" >&2; exit 1; }

# Started over ssh: the display and the look of the running Plasma session (SESSION_ENV=1).
if [ "${SESSION_ENV:-0}" = 1 ]; then
	pid=$(pidof plasmashell | cut -d' ' -f1)
	[ -n "$pid" ] || { echo "run.sh: no plasmashell for SESSION_ENV" >&2; exit 1; }
	eval "$(tr '\0' '\n' < /proc/$pid/environ | grep -E '^(WAYLAND_DISPLAY|DISPLAY|XDG_RUNTIME_DIR|XDG_CURRENT_DESKTOP|XDG_SESSION_TYPE|QT_[A-Z_]*|KDE_[A-Z_]*|PLASMA_[A-Z_]*|GDK_SCALE|LANG|LC_[A-Z]*)=' | sed "s/'/'\\\\''/g; s/=\(.*\)/='\1'/; s/^/export /")"
fi
export XDG_DATA_HOME="$DIR/data" XDG_CACHE_HOME="$DIR/cache" XDG_CONFIG_HOME="$DIR/config"
mkdir -p "$XDG_CONFIG_HOME"
# The look of the session (colours, fonts, icons), but the settings of Postling at their defaults.
[ -f "$XDG_CONFIG_HOME/kdeglobals" ] || [ ! -f "$HOME/.config/kdeglobals" ] || cp "$HOME/.config/kdeglobals" "$XDG_CONFIG_HOME/"
rm -f "$XDG_CONFIG_HOME/postlingrc"
export POSTLING_PERF_IDS="$DIR/perf-ids.txt"
OUT=${OUT:-$DIR/perf-results.tsv}
export POSTLING_PERF_REPS=${REPS:-7} POSTLING_PERF_ONLY=${ONLY:-}

run_one() { # mode out
	POSTLING_PERF=$1 POSTLING_PERF_OUT=$2 PERF_LIB=$LIB PERF_APP=$APP timeout ${TIMEOUT:-900} \
		dbus-run-session -- sh -c 'export POSTLING_PERF_T0=$(date +%s%N); LD_PRELOAD="$PERF_LIB" exec "$PERF_APP"' 2>&1 |
		grep -E '^postling-perf:|^\||^##' | grep -vE '^\|---|^\| Schritt' || true
}

if [ "$MODE" = all ] || [ "$MODE" = cold ]; then
	: > "$OUT.cold"
	echo "# warm-up (caches of icons, fonts and QML; not counted)"
	run_one cold /dev/null > /dev/null
	i=1
	while [ $i -le "$RUNS" ]; do
		echo "# cold run $i/$RUNS"
		run_one cold "$OUT.cold" | grep -E '^postling-perf: (1\.|Kalt)'
		i=$((i + 1))
	done
	cat "$OUT.cold" >> "$OUT"
fi
if [ "$MODE" = all ] || [ "$MODE" = steps ]; then
	: > "$OUT.steps"
	echo "# steps (REPS=$POSTLING_PERF_REPS${ONLY:+, ONLY=$ONLY})"
	run_one steps "$OUT.steps" | grep -E '^postling-perf: (scroll|a popped|no |the service|.*TIMEOUT)' || true
	cat "$OUT.steps" >> "$OUT"
fi
if [ "$MODE" = parts ]; then
	: > "$OUT.parts"
	echo "# parts (REPS=$POSTLING_PERF_REPS)"
	run_one parts "$OUT.parts" > /dev/null
fi
files=
case $MODE in
all) files="$OUT.cold $OUT.steps" ;;
*) files="$OUT.$MODE" ;;
esac
python3 "$HERE/summarize.py" $files
