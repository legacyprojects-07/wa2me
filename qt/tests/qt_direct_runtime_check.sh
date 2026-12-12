#!/usr/bin/env bash
# Offline host execution with real Qt 4, including the Qt4 JSON shim. Not an
# exact GCCE/Symbian build and not a live WhatsApp or TLS connectivity test.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
qmake=${QMAKE:-qmake}
version=$("$qmake" -query QT_VERSION)
case "$version" in
    4.*) ;;
    *) echo "This test requires Qt 4 qmake, got $version" >&2; exit 1 ;;
esac
qtlib=$("$qmake" -query QT_INSTALL_LIBS)
work=$(mktemp -d "${TMPDIR:-/tmp}/openknot-qt-runtime.XXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
"$qmake" "$root/qt/tests/qt_direct_runtime.pro" 'QMAKE_CXXFLAGS+=-std=gnu++98'
make -j"${JOBS:-2}"
export LD_LIBRARY_PATH="$qtlib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
./qt_direct_runtime
mkdir production
cd production
"$qmake" "$root/qt/tests/qt_websocket_production.pro" 'QMAKE_CXXFLAGS+=-std=gnu++98'
make -j"${JOBS:-2}"
./qt_websocket_production
cd ..
if [[ ${WA_QT_TLS_TEST:-0} == 1 ]]; then
    python3 "$root/qt/tests/test_websocket_loopback.py" ./qt_direct_runtime --include-upload
    python3 "$root/qt/tests/test_websocket_loopback.py" ./production/qt_websocket_production
else
    echo 'Local TLS WebSocket test skipped (set WA_QT_TLS_TEST=1 to enable).'
fi
