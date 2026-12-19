#!/bin/sh
# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: BSD-3-Clause
# Writes po/postling.pot from the sources. Run in the top folder.
xgettext --from-code=UTF-8 -C --kde -ci18n -ki18n:1 -ki18nc:1c,2 -ki18np:1,2 -ki18ncp:1c,2,3 \
	--no-location --package-name=postling --msgid-bugs-address=https://github.com/masterxq/postling/issues \
	-o po/postling.pot $(find src -name '*.cpp' -o -name '*.h' -o -name '*.qml' | LC_ALL=C sort)
