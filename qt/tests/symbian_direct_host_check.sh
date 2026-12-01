#!/usr/bin/env bash
# Build/link the exact experimental Symbian source manifest with a *host*
# Qt 4.7.4 Core/Gui/Network and host C++98 compiler. Not a Symbian build.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
qmake=${QMAKE:-qmake}
version=$("$qmake" -query QT_VERSION)
if [[ "$version" != 4.7.4 ]]; then
    echo "Qt 4.7.4 qmake required, got $version" >&2
    exit 1
fi
work=$(mktemp -d "${TMPDIR:-/tmp}/openknot-direct-host.XXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
"$qmake" "$root/qt/tests/symbian_direct_host.pro"
make -j"${JOBS:-2}"
test -x ./openknot_direct_host_check
echo 'Experimental direct GUI C++98 host compile/link: PASS (not GCCE or device)'
