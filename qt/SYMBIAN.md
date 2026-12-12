# Symbian direct client: build succeeds, device verification pending

**Milestone status (2026-11-24):** the experimental target **builds
end-to-end with the real SDK** — `sbs -c arm.v5.udeb.gcce4_4_1` compiles
with **0 errors** (one known enum-size linker warning), links
`openknotdirect.exe` and signs `openknotdirect.sis` (debug-armv5). The
Qt Quick UI is implemented and the silent launch failure is fixed. What
has **not** happened: connecting a phone, deploying, or any live
WhatsApp verification. See [`../HANDOVER.md`](../HANDOVER.md) for the
full milestone list, challenges/lessons, bridge contract and next steps.

The target is a **direct WhatsApp Web connection with no proxy** using Qt 4.7.4
and the bundled GCCE 4.4.1 (`arm.v5.udeb.gcce4_4_1` or
`arm.v5.urel.gcce4_4_1`). **Compiler compatibility is now verified by a
successful debug build** (release build and device runtime are not yet
verified). `qt/openknot.pro` stops by default; an explicit opt-in selects the
experimental direct-only source set. No proxy is
included. `qt/legacy/` remains historical reference, not the requested solution.

The Qt-free protocol core and an earlier widget-based revision of this target
were checked with host C++98 and Qt 4.7.4. The current Qt Quick source set has
also compiled and linked against a host Qt 4.7.4 build; this is not a Symbian
build or device test. The current source set additionally builds with the real
Symbian^3 Qt 4.7.4 SDK and GCCE 4.4.1 as described above, with the known SDK
enum-size linker warning. None of those results validates device behavior,
security, pairing or message delivery.

The experimental interface uses Qt Quick 1 (`QDeclarativeView`) and the native
`com.nokia.symbian 1.1` QML components, not embedded widgets. The SDK must
provide Qt Declarative, and the phone must have the corresponding Qt Quick
Components for Symbian installed. If that QML import is missing, or any QML
document fails to load, the interface will not load; the application now
**appends every QML error to `symbilinklog.txt` and shows it in an on-screen
dialog** before exiting (previously it exited silently). Package
the required runtime separately if it is not already installed. The project
embeds `symbian/qml/main.qml` through `symbian/qml.qrc`; rerun qmake after
copying the changed files. The client remains direct-only, without a proxy.

### QML rules learned the hard way (QQC 1.1 on device)

The first UI revision built fine but the app exited instantly on launch.
Root cause: **QQC 1.1 `Page` has no `title` property** — assigning it fails
document creation, `QDeclarativeView::status` becomes `Error`, and
`main.cpp` returned 1 without showing anything. All of the following are
also wrong and were fixed in commit `54a67ca`:

- `Page { title: ... }` → draw titles as `Text` inside the page content.
- `initialPage: PageStack { ... }` → `initialPage` must be a `Page`;
  a nested PageStack auto-pushes its own initialPage on completion.
- `stack.push(someComponentScopedId, ...)` → ids inside `Component {}`
  are invisible outside it; push the `Component` itself with a
  properties map: `app.pageStack.push(factory, { jid: ..., name: ... })`.
- `Rectangle { padding: 8 }` → no `padding` in Qt Quick 1; size content
  explicitly (`x/y/width` + `childrenRect.height`).
- `onCountChanged` on a delegate `Column` (no `count`) → belongs on the
  `ListView`.
- `.trim()` in QML → QtScript is ES3, there is no `trim()`; use
  `replace(/^\s+|\s+$/g, "")` or trim in C++.

Device-proven constructs (from the last revision that ran on the phone
and the QQC sources): `TextField.placeholderText`,
`ScrollDecorator.flickableItem`, `ListItem.subItemIndicator/paddingItem/mode`,
`ListItemText.role` (`"Title"`/`"Subtitle"`), `Text.maximumLineCount`,
forward id references in bindings, and `Component {}` factories declared
as `PageStackWindow` children (BelleChat pattern).

The app explicitly requests the Symbian^3 partial-screen keyboard after
QApplication starts. Keyboard behavior and all new QML components require
actual-device testing in portrait and landscape. Older Symbian releases or
firmware/input methods without partial-screen support may behave differently.

Chats and messages are displayed when received live or supplied by WhatsApp's
history sync (including inline bootstrap); historical media can be downloaded
when metadata and the CDN file remain available. The account-scoped history
cache is stored beside the credentials file (up to 16 MiB), and contains message
content and media keys in **unencrypted plaintext**. It is written after a short
delay and on normal shutdown; a crash can lose recent changes. If saving fails,
the app reports the error and keeps the previous cache. A damaged cache is not
overwritten automatically. Logout removes the current account's cache and its
backup/temporary files; this is not secure erasure. The checksum detects
accidental corruption, not deliberate tampering. Data lost before this cache was
implemented cannot be recovered from it; the service may not resend old history.
Only the subset of message fields implemented by this client is cached.

The QML chat list now uses native Symbian ListItem controls. Startup no longer
forces portrait-sized dimensions, but a user-reported landscape startup crash
still needs to be rechecked on the device; no root cause has been confirmed.
Text and media sends use the direct backend and report failures; a queued send
is not a delivery. The
current media interface takes full device file paths, and drafts are deliberately
left in the input until cleared to avoid discarding text on an asynchronous
failure. No live-device send, receive, history completeness, media transfer or
QML runtime has yet been verified. LID/address and current server compatibility
are incomplete; do not assume every contact/chat will be provided.

**Device TLS:** the user reports the device has system-level TLS patches.
The Qt 4 socket now allows its backend to negotiate (`QSsl::AnyProtocol`)
instead of stopping before connection. Qt 4 cannot itself enforce a TLS 1.2
minimum via this API, so protocol policy depends on that device patch; normal
certificate verification remains enabled unless explicitly overridden. Host
loopback tests do not verify the device configuration.

**Pairing is experimental.** The E2EE pairing path now acknowledges `pair-device`,
rotates the full QR payload, checks the `pair-success` HMAC and account
signature, signs the device identity and persists it before replying. QR matrix
generation and synthetic pairing have independent host interoperability tests.
Hosted identities are deliberately rejected. Offline host Qt 4.7.4 runtime
tests exercise the pair-success callback with valid, invalid and failed-save
fixtures; local loopback also inspects pairing replies with synthetic Noise keys.
QR visibility/scan on a phone and the full exchange remain untested live.

Noise rejects chains without valid XEdDSA signatures under the pinned WhatsApp
root and a leaf key matching the server static key. This has synthetic-chain
and negative handshake tests, but has not been tested against a live server;
certificate validity dates are not yet checked. Actual phone TLS, certificate
store and connectivity still need validation. Host Qt 4 tests cover WebSocket
upgrade/header/frame parsing, and an optional local TLS server checks a trusted
handshake, rejection of a self-signed untrusted peer, masked client frames,
fragmentation, ping/pong and close. The loopback covers both the test and
production-configured socket; it does not validate the device TLS policy or any
WhatsApp connection.

Signal sessions and group sender keys are now separated by device, signed
pre-key signatures are verified, and remote device identities are pinned on
first use. **First use is not independently authenticated** and a later key
change is rejected; there is no user-facing verification or per-contact reset
flow yet. Newer LID/agent address handling is incomplete. Ratchet state, pins
and consumed pre-keys are saved as one operation, and upload progress is marked
only on server acknowledgement. The Signal receive ratchet and a new sender-key
distribution are staged and saved together in the credentials document; a host
failure-injection test checks retry behavior. Offline Qt 4.7.4 runtime tests also
exercise the real JSON store, replacement failures, backup recovery, restarts,
corrupt pre-key rejection, pre-key acknowledgement callbacks, send failures and
upload timeout. A local TLS loopback also exercises a queued encrypted pre-key
upload and a synthetic IQ acknowledgement, plus pairing replies using synthetic
Noise keys and pairing callbacks; they are not WhatsApp connections.
A successful message-send callback means locally queued, not delivered. Group
sends currently redistribute sender keys to participant devices each time,
since local queueing does not prove delivery. Disconnect cancels in-flight CDN
requests and fails pending sends; logout and disconnected credential-path changes
also clear account-scoped caches and ignore old network callbacks. Logout reports
credential-file deletion failures and blocks reconnect in the current process until
retried. These tests do not establish secure erasure or crash-safe
filesystem semantics or validate live network callbacks; credentials are not
encrypted at rest. The new storage schema deliberately refuses older
credentials without trust pins rather than silently trusting or overwriting them;
a recovery/migration UI is pending.
Group storage retains up to eight observed sender-key chains per group/device;
delayed distributions cannot rewind a known chain, and old-chain messages and
skipped keys survive rotation and restart. A ninth distinct rotation fails
closed rather than dropping replay protection; there is not yet a recovery or
reset UI. A pre-upgrade record can only retain its current chain, not rotations
already discarded by older builds. Interoperability with live rotation and
memory use on the device remain unverified.

**Randomness:** the Symbian branch calls `TRandom::SecureRandomL` and fails
closed on any leave, including insufficient entropy; other hosts currently use
`/dev/urandom` and fail if it is unavailable or short. A host stub tests the
adapter logic only. The Symbian SDK must supply `random.h` / `random.lib`, and
the provider and entropy failure paths must be validated on the actual device.
The experimental target requests `random.lib` and `NetworkServices`; qmake
output from a fake host SDK is checked, but the actual SDK import and runtime
provider have not been validated. The Symbian source manifest compiles the
unchanged QR generator through `symbian/qrcodegen_cpp.cpp` as C++98, avoiding
the SDK's default C90 mode for `.c` files.

## Checks during the port

```sh
./qt/tests/direct_cpp98_check.sh # host-compiled C++98 objects + vector tests
BAILEYS_DIR=/path/to/@whiskeysockets/baileys QR_DECODER_DIR=/path/to/jsqr/install ./qt/tests/direct_cpp98_check.sh # + interop and independent QR decode
./qt/tests/run_tests.sh          # full host core test suite
MOC=/path/to/qt4/moc ./qt/tests/qt4_check.sh # host syntax + Qt 4.7.4 moc
QMAKE=/path/to/qt4/bin/qmake ./qt/tests/qt_direct_runtime_check.sh # Qt 4 runtime + production socket configuration
WA_QT_TLS_TEST=1 QMAKE=/path/to/qt4/bin/qmake ./qt/tests/qt_direct_runtime_check.sh # + local TLS loopback
./qt/tests/gcce441_check.sh      # default guard and historical legacy checks only
QMAKE=/path/to/qt4/bin/qmake ./qt/tests/symbian_qmake_check.sh # generated MMP with fake SDK; not a compiler test
QMAKE=/path/to/qt4/bin/qmake ./qt/tests/symbian_direct_host_check.sh # full direct UI host C++98 link, needs Qt GUI
```

The offline runtime test requires a host Qt 4 Core/Network installation with
SSL classes enabled. One local run used Qt 4.7.4 built for the host with an
old, test-only OpenSSL 1.0.2 and host-compiler compatibility fixes. The host
GUI link used a separately built embedded Qt 4.7.4 with a host-only Qt `foreach`
workaround; it did not run or test the GUI. The optional TLS loopback uses that
test backend only; the obsolete OpenSSL version
is not a production recommendation. None of these tests run GCCE, link a Symbian executable, or
validate a device.
## First experimental SDK build attempt

**Result (2026-11-24): succeeded.** The steps below produced
`epoc32\release\armv5\udeb\openknotdirect.exe` and a self-signed
`openknotdirect.sis` with 0 compiler errors (one enum-size linker
warning from `usrt3_1.lib`). Qt Creator deployment failed only with
"No device is connected." The same commands work for rebuilds
(equivalently `sbs -c arm.v5.udeb.gcce4_4_1` from the SDK prompt).

The real GCCE 4.4.1 / Qt 4.7.4 SDK and a phone are still needed for
deployment and runtime verification. Verify that the
SDK has `random.h` declaring `TRandom::SecureRandomL`, its `random.lib` import,
and working STLport/exception support. The existence of the header/library does
not prove that the phone has a suitable CSPRNG provider. The client intentionally
has no insecure entropy fallback. Verify the device provider before using real
credentials or messages.

Delete the Qt Creator shadow build and use a clean build directory. For the
first attempt, use the project directory to avoid unverified shadow-build path
behavior (the generated files are ignored):

```bat
cd qt
set QT_GCCE_VERSION=4.4.1
qmake -spec symbian-sbsv2 openknot.pro "CONFIG+=openknot_experimental_symbian"
make debug-armv5-gcce4.4.1 -w
```

Without the explicit configuration flag qmake still stops intentionally. The
Qt SDK's SBS environment must expose `SBS_GCCE441BIN`; if the version-specific
make target is absent, check that the SDK environment and compiler are installed
and detected. Check that the actual SBS invocation uses `arm.v5.udeb.gcce4_4_1` (debug) or
`arm.v5.urel.gcce4_4_1` (release); inspect the compiler and linker errors if
it does not build. The experimental qmake target requests STL, GCCE exceptions,
`NetworkServices` and `random.lib`. Its unprotected UID `0xE2B4A907` is a
**provisional development identifier**, not a registered production UID; it may
collide with other software. Assign an appropriate UID before distribution.
On Symbian the UI uses Qt's application-private `DataLocation` for credentials;
changing the UID changes this directory and requires a deliberate migration.
Credentials remain unencrypted, and private-path behavior must be checked on
the actual device. Do not use the experiment as a production build.

The MMP generation test uses an empty fake SDK and a fake GCCE-bin directory;
it checks generated target names and SBS configuration only, and cannot verify
headers, an installed compiler or linker inputs. Some Qt 4 qmake binaries rebuilt on modern GCC mishandle Qt's
old GNU `foreach` macro and emit incomplete MMP rules (for example, missing
`STDCPP`); the check fails if that happens. A locally patched host-only qmake
using Qt's portable foreach implementation was used to inspect the MMP; it is
not the SDK's qmake. Device SDK qmake output must be inspected independently.
No claim of a working Symbian binary, SIS or live connection is made until the
real build and device tests succeed.
