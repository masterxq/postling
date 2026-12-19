#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# debian/build.sh [OUT]: build the Debian package of the committed HEAD in a
# throwaway debian:forky container for this machine's architecture, into OUT
# (default ../postling-deb). The arm64 package comes from GitHub Actions,
# which runs this on an arm64 machine. Uncommitted changes are not part of the
# build. The autotests run during the build.
#
# KIMAP with the additions Postling needs (libkimap-dev >= 26.08.2-2+pd2) and,
# for TUXLING=1, lull come from the APT registry codeberg.org/tuxling, or from
# the .deb files in LOCAL_DEBS (absolute path).
# TUXLING=1 (default): the build for the tuxling system (lull, system-wide
# back navigation). TUXLING=0: the build for general systems (build profile
# pkg.postling.notuxling), version suffix ~notuxling.
#
# The version is <project version>+git<commit date UTC, YYYYMMDD.HHMMSS>
# .g<commit>, so every later commit builds a higher version.
set -euo pipefail
cd "$(dirname "$0")/.."
ARCH=${ARCH:-$(case $(uname -m) in aarch64) echo arm64 ;; x86_64) echo amd64 ;; *) uname -m ;; esac)}
SUITE=${SUITE:-forky}
TUXLING=${TUXLING:-1}
LOCAL_DEBS=${LOCAL_DEBS:-}
OUT=$(mkdir -p "${1:-../postling-deb}" && cd "${1:-../postling-deb}" && pwd)
fail() { echo "build.sh: $*" >&2; exit 1; }

[ -z "$(git status --porcelain --untracked-files=no)" ] \
	|| echo "build.sh: uncommitted changes are left out, building HEAD" >&2
up=$(sed -n 's/^project(postling .*VERSION \([0-9.]*\)).*/\1/p' CMakeLists.txt)
[ -n "$up" ] || fail "no project version in CMakeLists.txt"
stamp=$(TZ=UTC git log -1 --date=format-local:%Y%m%d.%H%M%S --format=%cd HEAD)
rev=$(git rev-parse --short=7 HEAD)
V=$up+git$stamp.g$rev
PROFILES=
case $TUXLING in
1) ;;
0) V=$V~notuxling; PROFILES=pkg.postling.notuxling ;;
*) fail "TUXLING must be 0 or 1" ;;
esac
if [ -n "$LOCAL_DEBS" ]; then
	[ -d "$LOCAL_DEBS" ] && ls "$LOCAL_DEBS"/*.deb > /dev/null 2>&1 || fail "no .deb files in $LOCAL_DEBS"
fi
echo "postling $V for $ARCH (tuxling $TUXLING)"

W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
S=$W/postling-$V
mkdir -p "$S" "$W/local"
git archive HEAD | tar -x -C "$S"
[ -z "$LOCAL_DEBS" ] || cp "$LOCAL_DEBS"/*.deb "$W/local/"

# This build's changelog entry, dated by the commit
branch=$(git rev-parse --abbrev-ref HEAD)
{
	printf 'postling (%s) %s; urgency=medium\n\n' "$V" "$SUITE"
	printf '  * Build of %s at %s.\n\n' "$branch" "$(git rev-parse HEAD)"
	printf ' -- %s  %s\n\n' "$(sed -n 's/^Maintainer: //p' debian/control)" "$(git log -1 --format=%cD HEAD)"
	cat debian/changelog
} > "$S/debian/changelog"

docker run --rm --platform "linux/$ARCH" -e V="$V" -e TUXLING="$TUXLING" -e PROFILES="$PROFILES" \
	-e HUID="$(id -u)" -e HGID="$(id -g)" -v "$W:/b" -v "$OUT:/out" "debian:$SUITE" sh -c '
set -eu
trap "chown -R \$HUID:\$HGID /out /b" EXIT
export DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8
cd /b/postling-$V
if [ -z "$(ls /b/local)" ]; then
	# The registry is reached over https: certificates first, or apt skips it.
	apt-get update -qq > /tmp/apt.log 2>&1 || { tail -20 /tmp/apt.log; exit 1; }
	apt-get install -y -qq --no-install-recommends ca-certificates >> /tmp/apt.log 2>&1 || { tail -20 /tmp/apt.log; exit 1; }
	# Only KIMAP, lull and liblinauto-car of the registry are needed; everything else comes from Debian.
	cp debian/tuxling-registry.asc /usr/share/keyrings/tuxling-registry.asc
	printf "Types: deb\nURIs: https://codeberg.org/api/packages/tuxling/debian\nSuites: testing\nComponents: main\nSigned-By: /usr/share/keyrings/tuxling-registry.asc\n" \
		> /etc/apt/sources.list.d/tuxling.sources
	printf "Package: *\nPin: origin codeberg.org\nPin-Priority: 100\n\nPackage: src:kimap src:lull src:linauto\nPin: origin codeberg.org\nPin-Priority: 1001\n" > /etc/apt/preferences.d/tuxling
fi
apt-get update -qq > /tmp/apt.log 2>&1 || { tail -20 /tmp/apt.log; exit 1; }
apt-get install -y -qq --no-install-recommends build-essential dpkg-dev fakeroot ca-certificates xz-utils >> /tmp/apt.log 2>&1 \
	|| { tail -20 /tmp/apt.log; exit 1; }
if [ -n "$(ls /b/local)" ]; then
	apt-get install -y -qq --no-install-recommends $(ls /b/local/*.deb | grep -v dbgsym) >> /tmp/apt.log 2>&1 || { tail -40 /tmp/apt.log; exit 1; }
fi
export DEB_BUILD_PROFILES="$PROFILES"
apt-get build-dep -y --arch-only --no-install-recommends ${PROFILES:+-P $PROFILES} ./ >> /tmp/apt.log 2>&1 || { tail -40 /tmp/apt.log; exit 1; }
export DEB_BUILD_OPTIONS="noautodbgsym parallel=$(nproc)"
dpkg-buildpackage --build=source,any -us -uc ${PROFILES:+-P$PROFILES} > /b/build.log 2>&1 || { cp /b/build.log /out/failed_build.log; tail -80 /b/build.log; exit 1; }
cd /b
cp postling_$V*.deb postling_$V.dsc postling_$V.tar.* postling_$V*.buildinfo /out/
cp build.log /out/postling_${V}_build.log'

cd "$OUT"
deb=postling_${V}_$ARCH.deb
[ -f "$deb" ] || fail "no $deb"
dpkg-deb -c "$deb" > "$W/contents"
grep -q '/postlingd$' "$W/contents" || fail "$deb: no postlingd"
grep -q '/usr/bin/postling$' "$W/contents" || fail "$deb: no application"
grep -q '/usr/lib/systemd/user/postlingd.service$' "$W/contents" || fail "$deb: no postlingd.service"
grep -q '/usr/share/dbus-1/services/io.github.masterxq.Postling1.service$' "$W/contents" || fail "$deb: no D-Bus service file"
grep -q '/usr/share/applications/io.github.masterxq.postlingd.desktop$' "$W/contents" || fail "$deb: no desktop entry for KOnlineAccounts"
grep -q '/locale/de/LC_MESSAGES/postling.mo$' "$W/contents" || fail "$deb: no translation"
dpkg-deb -f "$deb" Depends | grep -qE 'libkpim6imap6 \(>= 26\.08\.2-2\+pd[0-9]+' || fail "$deb: no dependency on the patched KIMAP"
sha256sum -- postling_"$V"_* postling_"$V".* > SHA256SUMS."$V"
cp SHA256SUMS."$V" SHA256SUMS
echo "version=$V" > VERSION
cat SHA256SUMS
