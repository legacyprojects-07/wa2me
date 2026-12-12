#!/usr/bin/env bash
# Generates and inspects the experimental Symbian MMP with Qt 4.7.4 qmake and
# a deliberately empty SDK. This cannot compile/link for Symbian or establish
# that the real device RNG, Qt backend, package, compiler or libraries work.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
qmake=${QMAKE:-qmake}
version=$("$qmake" -query QT_VERSION)
if [[ "$version" != 4.7.4 ]]; then
    echo "This qmake-generation check requires Qt 4.7.4; got $version" >&2
    exit 1
fi
work=$(mktemp -d "${TMPDIR:-/tmp}/openknot-symbian-qmake.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/project" "$work/sdk/epoc32/include" "$work/fake-gcce-bin"
cp "$root/qt/openknot.pro" "$work/project/"
cp -R "$root/qt/src" "$root/qt/symbian" "$work/project/"
cd "$work/project"
export EPOCROOT="$work/sdk/"
# qmake detects versions by environment variable and directory existence. This
# is a fixture to inspect generated commands, not an installed compiler.
export SBS_GCCE441BIN="$work/fake-gcce-bin"
export QT_GCCE_VERSION=4.4.1
if "$qmake" -spec symbian-sbsv2 openknot.pro > "$work/default.log" 2>&1; then
    echo 'FAIL: default Symbian configuration must not build accidentally' >&2
    exit 1
fi
if ! grep -q 'Direct Symbian client is not ready' "$work/default.log"; then
    cat "$work/default.log" >&2
    echo 'FAIL: default did not reach the intended opt-in guard' >&2
    exit 1
fi
"$qmake" -spec symbian-sbsv2 openknot.pro 'CONFIG+=openknot_experimental_symbian' > "$work/experimental.log" 2>&1 || {
    cat "$work/experimental.log" >&2
    exit 1
}
python3 - "$work/project" <<'PY'
import pathlib, re, sys
root = pathlib.Path(sys.argv[1])
mmp = (root / 'openknotdirect_exe.mmp').read_text(errors='replace').replace('\\', '/')
makefile = (root / 'Makefile').read_text(errors='replace')
for target, configuration in [('debug-gcce', 'arm.v5.udeb.gcce4_4_1'),
                              ('release-gcce', 'arm.v5.urel.gcce4_4_1'),
                              ('debug-armv5-gcce4.4.1', 'arm.v5.udeb.gcce4_4_1')]:
    if not re.search(r'^' + re.escape(target) + r':[^\n]*\n\t\$\(SBS\) -c ' +
                     re.escape(configuration) + r'\s*$', makefile, re.M):
        raise SystemExit('FAIL generated Makefile did not select ' + configuration + ' for ' + target)
pri = (root / 'symbian/direct_sources.pri').read_text()
required = [
    (r'^TARGET\s+openknotdirect\.exe\s*$', 'direct executable'),
    (r'^UID\s+0x100039CE\s+0xE2B4A907\s*$', 'provisional development UID'),
    (r'^LIBRARY\s+random\.lib\s*$', 'Symbian secure RNG import library'),
    (r'^LIBRARY\s+QtDeclarative\.lib\s*$', 'Qt Quick 1 library'),
    (r'^SOURCE\s+qrc_qml\.cpp\s*$', 'embedded QML resource'),
    (r'^LIBRARY\s+libstdcppv5\.lib\s*$', 'throwing STL implementation in empty SDK fixture'),
    (r'^STDCPP\s*$', 'Symbian standard C++ allocation behavior'),
    (r'^OPTION\s+GCCE\s+[^\n]*-fexceptions(?:\s|$)', 'GCCE exceptions enabled'),
    (r'^CAPABILITY\s+NetworkServices\s*$', 'network capability'),
]
for pattern, name in required:
    if not re.search(pattern, mmp, re.M | re.I):
        raise SystemExit('FAIL generated MMP missing ' + name +
                         ' (some host-built Qt4 qmake binaries mishandle foreach on modern compilers)')
source_dirs, generated = [], set()
for raw in mmp.splitlines():
    parts = raw.split()
    if not parts:
        continue
    if parts[0].upper() == 'SOURCEPATH' and len(parts) == 2:
        source_dirs = [parts[1]]
    elif parts[0].upper() == 'SOURCE' and len(parts) == 2 and not parts[1].startswith(('moc_', 'qrc_')):
        if not source_dirs:
            raise SystemExit('FAIL SOURCE without SOURCEPATH')
        path = (root / source_dirs[0] / parts[1]).resolve()
        if not path.is_file() or root.resolve() not in path.parents:
            raise SystemExit('FAIL missing or external source: ' + str(path))
        generated.add(path)
expected = set()
source_part = pri.split('SOURCES +=', 1)[1]
for rel in re.findall(r'\$\$PWD/([^\s\\]+\.(?:cpp|c))', source_part):
    expected.add((root / 'symbian' / rel).resolve())
if generated != expected:
    raise SystemExit('FAIL source manifest mismatch: missing=%s extra=%s' %
                     (sorted(map(str, expected - generated)), sorted(map(str, generated - expected))))
if any('/legacy/' in str(x) or x.name == 'api_client.cpp' for x in generated):
    raise SystemExit('FAIL proxy source in direct-only build')
if not (root / 'symbian/qrcodegen_cpp.cpp').resolve() in generated or any(x.name == 'qrcodegen.c' for x in generated):
    raise SystemExit('FAIL QR generator must use the C++ wrapper, not a C90 compilation')
for header in ('mainwindow', 'whatsapp_direct', 'websocket', 'qrwidget'):
    if not re.search(r'^SOURCE\s+moc_' + header + r'\.cpp\s*$', mmp, re.M | re.I):
        raise SystemExit('FAIL missing moc for ' + header)
print('Symbian qmake/MMP contract: PASS (%d direct sources; fake SDK only)' % len(generated))
PY
