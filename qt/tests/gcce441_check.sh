#!/usr/bin/env bash
# Historical legacy-source checks and the default Symbian fail-closed gate.
# A pass does NOT validate the opt-in direct Symbian build.
#
# Confirms that the unfinished direct target requires explicit opt-in; the
# other checks exercise the historical legacy proxy sources, not the direct app.
# Host checks do not prove GCCE compatibility or an operational device build.
#
# Usage:
#   ./qt/tests/gcce441_check.sh
#   QT4_INC=/path/to/qt4/include ./qt/tests/gcce441_check.sh
#   MOC=/path/to/moc QT4_INC=/path/to/qt4/include ./qt/tests/gcce441_check.sh
set -euo pipefail
cd "$(dirname "$0")/../.."

fail=0
WORK=${TMPDIR:-/tmp}/openknot-gcce441
mkdir -p "$WORK"

require() {
    local description="$1" file="$2" pattern="$3"
    if grep -Eq -- "$pattern" "$file"; then
        echo "ok   $description"
    else
        echo "FAIL $description ($file)"
        fail=1
    fi
}

forbid() {
    local description="$1" file="$2" pattern="$3"
    if grep -Eq -- "$pattern" "$file"; then
        echo "FAIL $description ($file)"
        fail=1
    else
        echo "ok   $description"
    fi
}

echo "== default Symbian build requires explicit experimental opt-in"
python3 - <<'PY' || fail=1
import re, sys
text = open('qt/openknot.pro', encoding='utf-8').read()
match = re.search(r'\bsymbian\s*\{', text)
if not match:
    print('FAIL openknot.pro has no symbian{} branch')
    sys.exit(1)
start = match.end() - 1
depth = 0
end = None
for i in range(start, len(text)):
    if text[i] == '{':
        depth += 1
    elif text[i] == '}':
        depth -= 1
        if depth == 0:
            end = i
            break
if end is None:
    print('FAIL could not find the end of symbian{}')
    sys.exit(1)
block = text[start + 1:end]
checks = [
    ('default Symbian build is explicitly blocked', r'error\("Direct Symbian client is not ready', True),
    ('direct target requires experimental opt-in', r'!contains\(CONFIG,\s*openknot_experimental_symbian\)', True),
    ('direct source manifest selected', r'include\(symbian/direct_sources\.pri\)', True),
    ('STL enabled for direct core', r'CONFIG\s*\+=\s*stl', True),
    ('secure RNG library selected', r'LIBS\s*\+=\s*-lrandom', True),
    ('network capability requested', r'TARGET\.CAPABILITY\s*=\s*NetworkServices', True),
    ('legacy proxy not selected', r'legacy/', False),
    ('proxy API client not selected', r'src/api_client\.cpp', False),
]
bad = 0
for description, pattern, wanted in checks:
    found = re.search(pattern, block) is not None
    if found == wanted:
        print('ok   %s' % description)
    else:
        print('FAIL %s' % description)
        bad += 1
sys.exit(1 if bad else 0)
PY

echo
echo "== docs and stale upgrade artifacts"
require "SYMBIAN.md names the debug SBS variant" qt/SYMBIAN.md 'arm\.v5\.udeb\.gcce4_4_1'
require "SYMBIAN.md names the release SBS variant" qt/SYMBIAN.md 'arm\.v5\.urel\.gcce4_4_1'
require "SYMBIAN.md documents qmake" qt/SYMBIAN.md 'qmake -spec symbian-sbsv2'
require "SYMBIAN.md documents a clean re-qmake" qt/SYMBIAN.md '[Cc]lean|[Dd]elete.*shadow build'
require "SYMBIAN.md points at the legacy sources" qt/SYMBIAN.md 'qt/legacy/'
forbid "SYMBIAN.md has no GCCE 4.6.3 upgrade path" qt/SYMBIAN.md '4\.6\.3|gcce4_6_3|Qt 5/6'
forbid "root README has no GCCE 4.6.3 upgrade path" README.md '4\.6\.3|gcce4_6_3|Qt 5/6 desktop'
forbid "QT_PORT.md has no GCCE 4.6.3 upgrade path" QT_PORT.md '4\.6\.3|gcce4_6_3|Qt 5/6 desktop'

for stale in qt/tools/gcce463 qt/tests/gcce463_check.sh qt/tests/gcc46_check.sh; do
    if [[ -e "$stale" ]]; then
        echo "FAIL stale artifact still exists: $stale"
        fail=1
    else
        echo "ok   stale artifact removed: $stale"
    fi
done

echo
echo "== C++98 build gate"
GATE_SRC="$WORK/compat_gate.cpp"
printf '#include "compat.h"\nint main() { return 0; }\n' > "$GATE_SRC"
GATE_CXX=${CXX:-g++}
if "$GATE_CXX" -std=gnu++0x -DOPENKNOT_SYMBIAN_LEGACY=1 -fsyntax-only \
        -I qt/legacy "$GATE_SRC" >"$WORK/gate.log" 2>&1; then
    echo "FAIL legacy/compat.h accepted -std=gnu++0x"
    fail=1
else
    echo "ok   legacy/compat.h rejects -std=gnu++0x"
fi
if "$GATE_CXX" -std=gnu++98 -DOPENKNOT_SYMBIAN_LEGACY=1 -fsyntax-only \
        -I qt/legacy "$GATE_SRC"; then
    echo "ok   legacy/compat.h accepts -std=gnu++98"
else
    echo "FAIL legacy/compat.h rejected -std=gnu++98"
    fail=1
fi

echo
echo "== C++11 syntax scan on historical legacy sources"
python3 - <<'PY' || fail=1
import glob, re, sys

def strip_comments_and_strings(src):
    out = []
    i, n = 0, len(src)
    while i < n:
        if src.startswith('//', i):
            j = src.find('\n', i)
            i = n if j < 0 else j
        elif src.startswith('/*', i):
            j = src.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append('\n' * src[i:j].count('\n'))
            i = j
        elif src[i] in ('"', "'"):
            quote = src[i]
            out.append(' ')
            i += 1
            while i < n:
                if src[i] == '\\':
                    out.append('  ')
                    i += 2
                    continue
                if src[i] == quote:
                    out.append(' ')
                    i += 1
                    break
                out.append('\n' if src[i] == '\n' else ' ')
                i += 1
        else:
            out.append(src[i])
            i += 1
    return ''.join(out)

patterns = [
    ('nullptr', r'\bnullptr\b'),
    ('constexpr', r'\bconstexpr\b'),
    ('enum class', r'\benum\s+class\b'),
    ('noexcept', r'\bnoexcept\b'),
    ('override', r'\boverride\b'),
    ('auto', r'\bauto\b'),
    ('decltype', r'\bdecltype\b'),
    ('alias template', r'\busing\s+[A-Za-z_]\w*\s*='),
    ('defaulted/deleted function', r'=\s*(?:default|delete)\s*;'),
    ('range-for', r'\bfor\s*\([^;()]*:[^;()]*\)'),
    ('lambda', r'(?<!operator)\[[^\]]*\]\s*(?:\([^)]*\)[^;{]*)?\{'),
    ('C++11 std library', r'std::(?:function|shared_ptr|unique_ptr|move|initializer_list)\b|<chrono>|<thread>|<random>|<cstdint>'),
]

files = sorted(glob.glob('qt/legacy/*.cpp') + glob.glob('qt/legacy/*.h') +
               ['qt/src/models.h', 'qt/src/qt4compat/json.cpp',
                'qt/src/qt4compat/json.h'])
bad = 0
for path in files:
    text = strip_comments_and_strings(open(path, encoding='utf-8').read())
    for name, pattern in patterns:
        for match in re.finditer(pattern, text, re.M):
            line = text.count('\n', 0, match.start()) + 1
            snippet = ' '.join(match.group(0).split())[:60]
            print('FAIL %s:%d: %s (%s)' % (path, line, name, snippet))
            bad += 1
if bad:
    print('%d C++11 construct(s) found in the GCCE 4.4.1 source set' % bad)
    sys.exit(1)
print('ok   %d source files are free of obvious C++11 syntax' % len(files))
PY

echo
echo "== moc header check"
if ./qt/tests/moc_check.sh >/tmp/openknot_gcce441_moc.log 2>&1; then
    tail -3 /tmp/openknot_gcce441_moc.log
else
    cat /tmp/openknot_gcce441_moc.log
    fail=1
fi

echo
echo "== Historical legacy Qt 4.7.4 C++98 syntax-only compile"
QT4_INC=${QT4_INC:-/tmp/qt4-headers}
CXX=${CXX:-g++}
FLAGS=(-std=gnu++98 -fsyntax-only -Wall -Wextra
       -DOPENKNOT_SYMBIAN_LEGACY=1
       -isystem "$QT4_INC" -isystem "$QT4_INC/QtCore"
       -isystem "$QT4_INC/QtGui" -isystem "$QT4_INC/QtNetwork"
       -I . -I qt/src -I qt/src/qt4compat -I qt/legacy)
if [[ -d "$QT4_INC/QtCore" && -d "$QT4_INC/QtGui" && -d "$QT4_INC/QtNetwork" ]]; then
    SOURCES=(qt/legacy/apiclient.cpp qt/legacy/mainwindow.cpp
             qt/legacy/main.cpp qt/src/qt4compat/json.cpp)
    for src in "${SOURCES[@]}"; do
        if "$CXX" "${FLAGS[@]}" "$src"; then
            echo "ok   $src"
        else
            echo "FAIL $src"
            fail=1
        fi
    done
else
    echo "skip Qt 4.7.4 syntax-only compile (QT4_INC is not a header tree;"
    echo "     run ./qt/tests/qt4_check.sh or set QT4_INC=/path/to/qt4/include)"
fi

echo
echo "== Qt 4.7.4 moc output (set MOC=/path/to/moc to enable)"
MOC_BIN=${MOC:-}
MOC_WORK="$WORK/moc"
if [[ -n "$MOC_BIN" && -x "$MOC_BIN" && -d "$QT4_INC/QtCore" ]]; then
    mkdir -p "$MOC_WORK"
    MOC_FLAGS=(-I qt/src -I qt/src/qt4compat -I qt/legacy
               -I "$QT4_INC" -I "$QT4_INC/QtCore"
               -I "$QT4_INC/QtGui" -I "$QT4_INC/QtNetwork")
    for h in qt/legacy/apiclient.h qt/legacy/mainwindow.h; do
        generated="$MOC_WORK/moc_$(basename "$h" .h).cpp"
        if "$MOC_BIN" "${MOC_FLAGS[@]}" "$h" -o "$generated" && \
           "$CXX" "${FLAGS[@]}" "$generated"; then
            echo "ok   Qt 4.7.4 moc output for $h compiles as C++98"
        else
            echo "FAIL Qt 4.7.4 moc output for $h"
            fail=1
        fi
    done
else
    echo "skip real moc run (set MOC to a Qt 4.7.4 moc binary;"
    echo "     the Qt SDK has one; qt4_check.sh can provide the header tree)"
fi

echo
if [[ "$fail" -eq 0 ]]; then
    echo "Fail-closed and historical legacy checks OK (not a direct build)"
else
    echo "GCCE 4.4.1 / Qt 4.7.4 legacy gate FAILED"
fi
exit "$fail"
