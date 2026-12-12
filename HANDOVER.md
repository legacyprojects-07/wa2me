# HANDOVER — OpenKnot Symbian/Qt direct client (wa2me)

> Written 2026-11-24 for handing this repository to a new agent.
> Read this first, then `qt/SYMBIAN.md` (deep status) and `QT_PORT.md`
> (port design). Branch: `arena/9d6e683e-wa2me`.
> Git history (linear): `2caf7fe` (base) ← `008c2a6` ← `a79c1b7` ←
> `54a67ca` ← `b12c04c` (tip). Everything in the workspace is tracked —
> `git status` must stay clean; commit and push `arena/9d6e683e-wa2me`
> after every change (no PR/merge, no other branches).

---

## 1. The task (acceptance criteria, verbatim intent)

Build a **direct-only WhatsApp client for Nokia Symbian^3** from this repo:

1. **Target toolchain is fixed:** Qt 4.7.4 + bundled GCCE 4.4.1
   (`arm.v5.udeb.gcce4_4_1` debug / `arm.v5.urel.gcce4_4_1` release).
   **No proxy, no compiler/Qt upgrades, no toolchain changes.** The user
   reports **system TLS patches on the device** — do not treat TLS as a
   blocker.
2. **Genuine Qt Quick 1 / QML UI** using real Qt Quick/Symbian controls
   (`QDeclarativeView` + `com.nokia.symbian 1.1`). **QGraphicsView /
   QWidget embedding and manually drawn widgets were explicitly rejected**
   by the user.
3. **UI requirements:**
   - Chat list screen with native `ListItem` delegates (name + preview),
     plus past history, not just live messages.
   - **More** button replaces Connect/Link on the main screen; **stats and
     log access live on a separate Settings/More screen**.
   - **Separate Chat screen**: message bubbles, chat name on top, back
     button, **date/time only in bubbles — no JIDs**, **no typing bar**
     in the chat screen.
   - **Save button must actually download media** (path resolution logic
     in C++, QML passes the filename).
   - Symbian^3 **split-screen (partial-screen) keyboard must stay enabled**
     (`Qt::AA_S60DisablePartialScreenInputMode = false`, set *after*
     `QApplication` construction, SymTube pattern).
4. **`symbilinklog.txt`** logging at `~/.openknot-qt/symbilinklog.txt`
   (i.e. `/home/user/.openknot-qt/...` on host paths) to debug
   `"send failed: key response contained no real devices"`.
5. **The built app must actually launch on the device** — it previously
   exited instantly back to the menu; root cause found and fixed (§4.7),
   and QML startup errors must now be **visible on screen**, never a
   silent `return 1`.
6. **User's local project config must be preserved:** the user copies the
   workspace to `C:\QtSDK\QtCreator\bin\Symbilink`, renames the project
   `Symbilink.pro`, and keeps
   `CONFIG += openknot_experimental_symbian` **before** the `symbian { }`
   block. Never edit that line away; always tell the user exactly which
   files changed.

---

## 2. Milestones achieved

| # | Milestone | Evidence |
|---|-----------|----------|
| M1 | **GCCE 4.4.1 build succeeds end-to-end** | `sbs -c arm.v5.udeb.gcce4_4_1` → **0 errors**, 1 warning (enum size, `usrt3_1.lib`); `epoc32\release\armv5\udeb\openknotdirect.exe` linked; `openknotdirect.sis` created and **self-signed** (debug-armv5). Deploy failed only with "No device is connected." |
| M2 | **Qt Quick 1 UI implemented** | `qt/symbian/qml/main.qml` (279 lines) loaded via `qml.qrc`; `PageStackWindow` + `com.nokia.symbian 1.1`; chat list / chat / more screens; QR overlay; `image://pairing/` provider. |
| M3 | **Launch failure root-caused and fixed** | See §4.7. Commit `54a67ca`. QQC 1.1 `Page` has **no `title` property**; assigning it failed document creation → `main.cpp` silently `return 1`. |
| M4 | **Startup errors are now visible** | `main.cpp` appends every `QDeclarativeError` to `symbilinklog.txt` **and** shows a `QMessageBox` ("SymbiLink - QML Error") before exiting. |
| M5 | **symbilinklog.txt works, single unified path** | `main.cpp` (startup truncate + error append) and `DirectWindow::writeLogToFile` both use `QDir::homePath() + "/.openknot-qt/symbilinklog.txt"`. |
| M6 | **Key-response diagnostics** | `finishSend` prefixes `"key response contained no real devices: "`; `parseKeyResponse` logs sizes via `snprintf(buf,32,"%lu",(unsigned long)...)`. |
| M7 | **History + native list** | Snapshot cache beside credentials (≤16 MiB, plaintext), debounced `chatsChanged`/`messagesChanged`, status line `History X%: N chats, M messages` / `Loaded N cached chats, M messages`. |
| M8 | **S^3 keyboard enabled** | `main.cpp`: `QApplication::setAttribute(Qt::AA_S60DisablePartialScreenInputMode, false)` after app construction; QML `platformSoftwareInputPanelEnabled: true`. |
| M9 | **Host test suites pass** | `qt/tests/direct_cpp98_check.sh` (C++98 protocol core, incl. history suite 64/0) ✓; `qt_direct_runtime_check.sh` (host Qt 4.7.4 runtime: credentials, pairing callbacks, pre-key ack, network lifecycle) ✓; production socket tests ✓; optional Baileys/QR interop (`pairing_interop.mjs` full run) ✓. |
| M10 | **Whole tree pushed** | `b12c04c` added the remaining 137 files (direct core, qt4compat, tests, legacy, docs). `git status` clean; GitHub == workspace. |

**Honest limits of the above:** no live WhatsApp connection, no device
deploy (no phone attached), no on-device send/receive/history/media/QR
verification. Host tests are not device tests. The enum-size linker
warning, device CSPRNG (`random.lib`), and device TLS behavior remain
unverified on hardware.

---

## 3. Repository map

```
README.md                Node/Baileys backend overview + Qt status pointer
HANDOVER.md              this file
QT_PORT.md               design doc: porting Baileys → Qt (direct connection)
qt/
  README.md              Qt client build/run overview
  SYMBIAN.md             deep Symbian status, warnings, test limitations
  openknot.pro           qmake project (opt-in experimental Symbian target)
  openknot.pro.patch     reference patch of the pro changes
  CMakeLists.txt         host (C++11) build
  legacy/                SUPERSEDED proxy client (historical reference only)
  src/                   full host C++11 client
    direct/              Qt-free C++98 protocol core (the device uses this)
      whatsapp_direct.*  websocket lifecycle, handshake, stanza routing, pairing
      wa_proto.*         WA binary protocol encode/decode
      wa_message.*       message parsing + key-response diagnostics
      wa_history.*       history snapshot cache
      noise.* sha256.* x25519.* aes_gcm.* ed25519.*   crypto primitives
      signal.*           X3DH + Double Ratchet
      sender_key.*       group sender keys
      media_*.*          media crypto/upload/download
      pairing.*          E2EE QR pairing
      binary_node.* proto_min.* inflate.* wa_tokens.h
    qt4compat/           Qt 4.7 shims: json, websocket (RFC6455), qrwidget
    third_party/qrcodegen/
    api_client.* mainwindow.* main.cpp models.h   full host client
  symbian/               ★ THE DEVICE TARGET
    direct_sources.pri   shared direct-only source manifest (included by openknot.pro)
    main.cpp             QDeclarativeView entry, log init, error dialog, keyboard attr
    mainwindow.{h,cpp}   DirectWindow bridge (Q_PROPERTY/Q_INVOKABLE/slots)
    qml/main.qml         the UI (chat list / chat / more)
    qml.qrc              embeds qml/main.qml as :/qml/main.qml
    qrcodegen_cpp.cpp    C++ wrapper for qrcodegen
  tests/                 host test suites (see §6)
```

### Key commits

| SHA | What |
|-----|------|
| `008c2a6` | Restored UI overhaul, logging, keyboard fix, NSString→QString, std::to_string removal, qmake error() guard removed (8 files) |
| `a79c1b7` | GCCE build fixes: `messagesForJid` Q_INVOKABLE declaration, `#include <QTextStream>`, QVariantList return, QML bridge call fixes, `%zu`→`%lu` |
| `54a67ca` | **Launch fix**: main.qml rewritten (no `title:`, Page initialPage, Component factories, no Rectangle padding, …), visible QML error dialog, unified log path |
| `b12c04c` | Added all remaining 137 files (tests, legacy, direct core, qt4compat, docs) |

Orphaned pre-rewrite history still fetchable **by SHA** on GitHub (useful
references): `1cf82d9` (last QML version the user confirmed ran on the
phone — `gh api repos/legacyprojects-07/wa2me/contents/qt/symbian/qml/main.qml?ref=1cf82d9`),
also `ef01684`, `75d413c`, `01cc5ca`, `d87deb6`, `9514a1d`.

---

## 4. Challenges faced (and how each was solved)

### 4.1 UI approach rejected
QGraphicsView/QWidget embedding was **explicitly rejected** by the user.
Replacement: `QDeclarativeView` + Qt Quick 1 QML with native
`com.nokia.symbian 1.1` controls. Do not go back to widgets.

### 4.2 GCCE 4.4.1 / STLport has no modern C++
- `std::to_string`, `std::snprintf` **do not exist** → plain `snprintf`
  (from `<stdio.h>`) with `%lu` + explicit `(unsigned long)` casts.
- `%zu` unsupported → `%lu`. (`snprintf(buf,32,"%lu",(unsigned long)users.size())`)
- Everything in `qt/src/direct/` must stay **C++98-clean** (it is the
  device core); `qt/tests/direct_cpp98_check.sh` enforces this.

### 4.3 QString / std::string mismatch
`sendResult` took `std::string` while the Qt signal used `QString` →
fixed with `QString::fromStdString(error)`. Signal/slot signatures must
match exactly or `connect` silently fails.

### 4.4 Force-push lost files (user: "okay again you removed all other files :(")
Root cause: most of `qt/` was **never `git add`ed** — only 8 files were
tracked, so a history rewrite made them vanish from the branch.
**Remediated permanently in `b12c04c`: all 159 files are now tracked.**
Lesson: `git status` must be clean after every change; add new files
immediately, push `arena/9d6e683e-wa2me` every turn (user copies the
workspace and complains if GitHub diverges).

### 4.5 qmake `error()` guard
`qt/openknot.pro` had an `error(...)` block that aborted qmake → removed
(`d87e28a`). The `symbian { }` block still builds the experimental
target. **The user's local `Symbilink.pro` keeps
`CONFIG += openknot_experimental_symbian` before `symbian {` — preserve it.**

### 4.6 Build errors after restoring files (`a79c1b7`)
`messagesForJid` undeclared (added `Q_INVOKABLE QVariantList
messagesForJid(const QString&) const` to `mainwindow.h`), missing
`#include <QTextStream>` in `mainwindow.cpp`, duplicate declarations
removed, QML fixed (removed non-existent `QtQuick.Widgets` import,
`isConnected/isRegistered/logLine` calls that don't exist on the bridge).

### 4.7 Silent launch failure — root cause CONFIRMED and FIXED (`54a67ca`)
App built fine, tapped icon → returned to menu instantly.
`main.cpp`: `view.status()==Error` → `return 1` with only a qWarning
(nobody sees it on device).

Defects in `qt/symbian/qml/main.qml`, verified against **official QQC 1.1
Symbian sources** (`9smart/QQC_1_1_for_Symbian1`):

1. **`Page { title: ... }` — `Page` has NO `title` property** (only
   `status`, `pageStack`, `orientationLock`, `tools`). Assigning a
   non-existent property fails document creation → **the launch killer**.
   Titles are now plain `Text` inside page content.
2. `initialPage: PageStack { ... }` — a nested PageStack auto-pushes its
   own `initialPage` on `Component.onCompleted` → nested-stack mess.
   `PageStackWindow.initialPage` must be a **Page**.
3. `stack.push(chatPage, ...)` — `chatPage`'s id lives **inside**
   `Component {}` and is invisible outside → ReferenceError on tap.
   Navigation now uses `app.pageStack.push(componentFactory, {props})`.
4. `Rectangle { padding: 8 }` — `padding` does not exist in Qt Quick 1 →
   bubbles now size themselves: `height: bubbleCol.height + 16` with the
   inner column at `x:8, y:8, width: parent.width-16,
   height: childrenRect.height`.
5. `onCountChanged: positionViewAtEnd()` was on a delegate `Column`
   (no `count` property) → moved onto the `ListView`.
6. Undefined `address` TextField id in the composer → restored (`Open`
   button opens a typed JID).
7. **QtScript is ES3: `String.prototype.trim()` does NOT exist** → use
   `text.replace(/^\s+|\s+$/g, "")` or let C++ `trimmed()` handle it.
8. Removed a bogus `QObject::connect(&controller, SIGNAL(logLine(QString)), …)`
   — `DirectWindow` has no `logLine` signal (Qt4 `connect` fails with a
   warning, but it was dead code).

**Verified-good QML constructs** (device-proven, from the old working
`main.qml` at `1cf82d9` + QQC sources): `TextField.placeholderText`,
`ScrollDecorator.flickableItem`, `ListItem.subItemIndicator/paddingItem/mode`,
`ListItemText.role` (`"Title"`/`"Subtitle"`), `Text.maximumLineCount`
(QtQuick 1.1), `ListView.onCountChanged: positionViewAtEnd()`, forward id
references in bindings, `Component {}` factories as `PageStackWindow`
children (BelleChat pattern: `marknotgeorge/BelleChat`).

### 4.8 Reference-source availability
- `qt/qt-components` on GitHub → **404 (repo gone)**. Working mirrors:
  `9smart/QQC_1_1_for_Symbian1` (official QQC 1.1 Symbian QML — primary),
  `yeatse/tbclient` (`qml/symbian1/PageStackWindow.qml`),
  `marknotgeorge/BelleChat` (device-proven app pattern),
  `nemomobile/qt-components` (Meego only — no Symbian).
- Local Qt 4.7.4 source under `/tmp/wa-qt4-src` is **pruned/gone** —
  verify QML1 API against the QQC repos, not local grep.

### 4.9 Standing warnings (never claim these are fixed)
- Enum-size linker warning from `usrt3_1.lib` (1 warning, harmless so far).
- Device CSPRNG: Symbian branch uses `TRandom::SecureRandomL` and fails
  closed on leave; `random.lib` presence/entropy **unverified on device**
  (host stub tests logic only).
- Credentials file + history cache are **unencrypted plaintext**; cache
  ≤16 MiB beside credentials; checksum = corruption detection only.
- Landscape startup crash: user-reported earlier, **root cause never
  confirmed** — retest on device.
- Partial initial sync shows a misleading `0% 0 chats 0 messages` before
  history starts; status formatting exists (`onHistory`) but timing not
  investigated on device.
- E2EE QR pairing, Signal TOFU trust, group sender-key redistribution —
  host-tested only, never live.
- No live WhatsApp / device verification of anything.

---

## 5. QML ↔ C++ bridge contract (`qt/symbian/mainwindow.{h,cpp}`)

Context property name: **`bridge`** (a `DirectWindow`).

**Properties (with NOTIFY):**
| Property | Type | Meaning |
|---|---|---|
| `status` | QString | status line text (history %, errors, results) |
| `currentJid` | QString | open chat |
| `chats` | QVariantList | rows: `jid, title, preview, …` |
| `messages` | QVariantList | rows for `currentJid`, refreshed on `messagesChanged` |
| `qrRevision` | int | bumps to refresh QR image |
| `qrVisible` | bool | QR overlay visible |

**Invokables:** `openChat(jid) -> bool` (trims, sets current, emits
`currentChanged`+`messagesChanged`), `sendText(text)`,
`sendMedia(path, caption)`, `downloadMedia(id, path)` (relative paths
resolved to `QDesktopServices::DataLocation`; refuses existing files),
`messagesForJid(jid) -> QVariantList`, `showQr()`, `hideQr()`.

**Slots:** `connectDirect()`, `writeLogToFile(line)`.

**Message row keys:** `msgId, sender, senderName, body, media, filename,
hasMedia, state, fromMe, time` (`time` = `"dd MMM hh:mm"`).
`senderName` falls back to `senderJid` — **never render sender fields in
bubbles** (requirement: no JIDs).

**QR image:** `source: "image://pairing/" + bridge.qrRevision`
(`PairingImageProvider` registered in `main.cpp`).

**History signals:** `onHistory(progress, chats, messages)` →
`"History X%: N chats, M messages"`; `onHistoryRestored` →
`"Loaded N cached chats, M messages"`.

---

## 6. Build & test instructions

### Device build (what the user runs, Windows Qt SDK 1.2.1 / Symbian3Qt474)
1. Copy the workspace to `C:\QtSDK\QtCreator\bin\Symbilink`.
2. Project file must be named **`Symbilink.pro`** (copy of
   `qt/openknot.pro`), with **`CONFIG += openknot_experimental_symbian`**
   on its own line **before** `symbian { }`. Do not remove it.
3. Re-run qmake after copying changed files (qrc embeds `qml/main.qml`).
4. Build kit **GCCE 4.4.1** / `arm.v5.udeb.gcce4_4_1` (debug) — expect
   0 errors + the known enum-size warning; SIS is self-signed.
5. Deploy needs the phone connected (Qt Creator / `sisinstall`).
6. Changed files for a given fix: list them explicitly for the user.

### Host tests (Linux sandbox or any host with Qt 4)
```bash
# C++98 protocol core (no Qt needed) — must pass:
./qt/tests/direct_cpp98_check.sh

# Qt 4.7.4 runtime tests (needs host Qt4 qmake):
QMAKE=/path/to/qt4/bin/qmake ./qt/tests/qt_direct_runtime_check.sh

# Add local TLS/WebSocket/pre-key/pairing loopback tests:
WA_QT_TLS_TEST=1 QMAKE=... ./qt/tests/qt_direct_runtime_check.sh

# Others: qt4_check.sh, symbian_direct_host_check.sh,
# symbian_qmake_check.sh, moc_check.sh, run_tests.sh,
# gcce441_check.sh (documents the device build check)
```
Vector generators/verifiers are `tests/gen_*.mjs` + `tests/verify_*.mjs`
(Node). None of these connect to WhatsApp.

### Debugging on device
`symbilinklog.txt` = `QDir::homePath() + "/.openknot-qt/symbilinklog.txt"`
(truncated at startup, appended by `writeLogToFile` and by the QML-error
handler). If the app fails to start you now get an **on-screen QML error
dialog** — capture its text, it names the exact line/property.

---

## 7. Open work (next steps, roughly in priority order)

1. **Deploy + launch verification on the phone** (device was never
   connected in sandbox). Confirm the Chat List appears; if the error
   dialog shows, fix the named QML issue. Test portrait AND landscape
   (the old landscape startup crash is still unexplained).
2. **Live functional tests:** Connect → QR link → history sync → open
   chat → send text → media Save (download) → More screen stats/log.
   Use `symbilinklog.txt` to chase
   `send failed: key response contained no real devices` (diagnostics
   already instrumented in `wa_message.cpp`/`whatsapp_direct.cpp`).
3. **Partial initial sync UX:** status briefly shows
   `0% 0 chats 0 messages` — investigate ordering of `onHistory` vs
   cache restore; consider suppressing 0-state or labeling it
   "connecting…".
4. **Landscape startup crash:** reproduce with logs, likely
   orientation/anchor related (older fix anchored overlays to
   `parent`/`composer.top`; keyboard attribute enabled).
5. Device CSPRNG (`random.lib`) and TLS-patch behavior validation.
6. Security hardening backlog: encrypt credentials/history cache,
   trust-verification UI (TOFU), schema-recovery/migration UI,
   sender-key chain reset UI (9th rotation currently fails closed).
7. Group sends re-distribute sender keys every time (no local queue
   proof of delivery) — revisit after live testing.

---

## 8. Working agreement for the next agent

- Branch: **`arena/9d6e683e-wa2me` only**; push after every change;
  **no PRs, no merges, no other branches.**
- **`git status` must be clean** (everything tracked since `b12c04c`).
  Never force-push; that already destroyed files once (§4.4).
- Preserve the user's constraints: GCCE 4.4.1 / Qt 4.7.4, direct only,
  no proxy, no upgrades; `CONFIG += openknot_experimental_symbian`
  untouched; S^3 split keyboard enabled; QML (not widgets); More/Chat/
  Settings screen design; Save = real download; symbilinklog.txt.
- Answer completely — the user has complained about partial answers —
  and always list exact changed files + build steps for their Windows
  copy.
- Do not claim device/live verification that hasn't happened. Keep the
  warnings in §4.9 honest in every doc you touch.
- QML gotchas (§4.7) apply forever: no `Page.title`, no `padding` on
  QtQuick1 items, no `.trim()` in QML, Component-scoped ids,
  `initialPage` = a Page, navigate via `app.pageStack` + Component
  factories.
