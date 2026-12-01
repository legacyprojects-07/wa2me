# OpenKnot Qt client

**Symbian direct mode is in progress, not a working device build.**
The `symbian{}` qmake profile deliberately stops by default instead of building
the superseded `legacy/` proxy client; an explicit opt-in target is available
for the first SDK build experiment. The intended target remains
GCCE 4.4.1 / Qt 4.7.4 with direct transport and no proxy. See
[`SYMBIAN.md`](SYMBIAN.md) for current status and test limitations.

Offline credential, pairing-callback, pre-key acknowledgement and network
lifecycle tests can run with a host Qt 4 installation using
`QMAKE=/path/to/qt4/bin/qmake ./qt/tests/qt_direct_runtime_check.sh`.
Set `WA_QT_TLS_TEST=1` to add local TLS/WebSocket, pre-key upload and pairing
reply loopback tests (using synthetic Noise keys and callbacks). None of
these tests connect to WhatsApp or validate the device TLS patch, GCCE or a
device. The experimental direct UI source set has also compiled and linked
with host Qt 4.7.4 and a C++98 compiler; it is not a Symbian build.

The non-Symbian profile builds the full C++11 host client.

## Build

### Full host client

The full sources need a C++11 compiler. CMake prefers Qt 4.7.4 when available;
the compatibility shims also allow newer host Qt installations:

```bash
cmake -S qt -B build/qt -DCMAKE_BUILD_TYPE=Release
cmake --build build/qt
```

Alternatively, `qmake openknot.pro && make` uses the `!symbian{}` branch.

---

## Run

### Historical legacy proxy client (not built for Symbian)

```bash
openknot-qt --url http://192.168.1.10:3000 --key YOUR_API_KEY
```

Use the PC's LAN address, not `127.0.0.1`, when the backend runs on another
machine. The UI can also set the URL and key at runtime. `--direct` and
`--creds` print a clear error and exit.

### Full host client

```bash
./build/qt/openknot-qt --url http://127.0.0.1:3000 --key $API_KEY
./build/qt/openknot-qt --direct
./build/qt/openknot-qt --direct --creds /path/to/creds.json
```

On non-Symbian hosts, direct mode currently requires `/dev/urandom` and fails
closed if it is unavailable. A Symbian `TRandom::SecureRandomL` adapter has been
added, but its SDK link and on-device behavior still need verification.
E2EE QR pairing is experimental and has not been tested live; hosted pairing
is unsupported. See `SYMBIAN.md`.

Direct mode needs TLS from the platform (`QSslSocket`). The device is reported
to have a system-level TLS patch; on Qt 4 the client allows that backend to
negotiate, but cannot itself enforce a TLS 1.2 minimum. Certificate verification
remains enabled by default. Setting `OPENKNOT_INSECURE_TLS=1` ignores certificate
errors, disables server authentication and is unsafe.

---

## Qt 4.7.4 compatibility layer (full client)

The full sources use only Qt 4.7.4 APIs. Newer-Qt conveniences are shimmed:

| Missing API | Replacement |
|---|---|
| `QJsonDocument/Object/Array/Value` | `qt4compat/json.{h,cpp}` |
| `QWebSocket` | `qt4compat/websocket.cpp` (RFC 6455 over `QSslSocket`) |
| functor `connect()` | `SignalHook` in `qt4compat/qt4compat.h` |
| `QHttpMultiPart` | hand-built multipart body in `api_client.cpp` |
| `QUrlQuery`, `QCommandLineParser` | `QUrl::addQueryItem`, manual argv parsing |
| `QStringLiteral`, `toHtmlEscaped`, `…SecsSinceEpoch` | `qt4compat.h` |

The historical legacy proxy client uses only the JSON shim; it does not compile
`qt4compat.cpp`, `websocket.*`, `callable.h` or `direct/`.

---

## Layout

```
openknot.pro          qmake: opt-in experimental direct Symbian / full host client
symbian/direct_sources.pri   shared direct-only source manifest
legacy/
  README.md           GCCE 4.4.1 feature scope
  compat.h            C++98 build gate
  apiclient.*         proxy REST client, QObject signal/slot only
  mainwindow.*        chat/QR/message UI
  main.cpp            argv parsing, rejects --direct/--creds
src/
  models.h            Chat / Message / Contact / GroupInfo (shared, C++98)
  main.cpp            full-client entry point
  api_client.*        full proxy REST client
  mainwindow.*        full UI (chat list, media, groups, QR dialog)
  qt4compat/
    json.*            QJson* for Qt 4.7 (parser + serialiser + COW value tree)
    qt4compat.*       string/date helpers + SignalHook
    websocket.*       RFC 6455 WebSocket client over QSslSocket
  direct/
    whatsapp_direct.* websocket lifecycle, handshake, stanza routing, experimental pairing
    binary_node.*     BinaryNode codec (Baileys WABinary port)
    wa_tokens.h       token dictionaries
    inflate.*         raw-DEFLATE decoder
    noise.*           Noise_XX_25519_AESGCM_SHA256 transport
    sha256.*          SHA-256 / HMAC / HKDF
    x25519.*          Curve25519 ECDH
    aes_gcm.*         AES-256-GCM / CBC / CTR
    proto_min.*       handshake protobuf
    ed25519.*         SHA-512 / Ed25519 / XEdDSA
    signal.*          Signal Protocol: X3DH + Double Ratchet
    wa_proto.*        WAProto subset: Message, HistorySync, notifications
    media_crypto.*    WhatsApp media keys + AES-CBC/HMAC blob crypto
    wa_history.*      HistorySync decrypt -> inflate -> parse -> chats
    sender_key.*      group sender keys
    media_upload.*    CDN upload/download
    wa_message.*      pre-key bundles, message/group metadata build+parse
tests/
  gcce441_check.sh    GCCE 4.4.1 project/source/docs gate + C++98 compile
  qt4_check.sh        real Qt 4.7.4 headers, C++11 and C++98 passes
  moc_check.sh        rejects declarations moc 4.7 cannot parse
  run_tests.sh        builds + runs the Qt-free protocol core suites
  test_*.cpp          codec/crypto/proto/noise/signal/message/media vectors
  verify_*.mjs        Node/libsignal interop phases
  gen_*.mjs           regenerate vectors from Baileys (`--regen`)
  *_vectors.txt       checked-in vectors (Baileys 6.7.22)
```

---

## Tests

```bash
./qt/tests/direct_cpp98_check.sh
./qt/tests/gcce441_check.sh
./qt/tests/qt4_check.sh
./qt/tests/moc_check.sh
./qt/tests/run_tests.sh
BAILEYS_DIR=/path/to/node_modules/@whiskeysockets/baileys ./qt/tests/run_tests.sh
```

`direct_cpp98_check.sh` compiles the converted protocol primitives as C++98 and
runs vector tests against those objects. It is not an SDK or device test.

`gcce441_check.sh` verifies the fail-closed Symbian branch, rejects stale toolchain
upgrade artifacts, scans the legacy source set for C++11 syntax, and compiles it
with `-std=gnu++98` against a Qt 4.7.4 header tree when available.
`qt4_check.sh` also compiles the full C++11 sources against the same Qt 4.7.4
headers, so neither source set can accidentally use a newer Qt API.

`run_tests.sh` covers the full client's protocol core:

```
=== BinaryNode codec ===   decode+re-encode byte parity
=== raw DEFLATE ===        inflateRaw vs Node zlib
=== crypto ===             SHA/HMAC/HKDF/X25519/AES-GCM/CBC
=== handshake protobuf === encoders vs protobufjs output
=== Noise transport ===    key schedule vs Baileys NoiseHandler
=== Pairing ===            HMAC/signatures, synthetic negative cases, optional Baileys interop
=== QR generation ===       C++98 encoder, optional independent decoder
=== Ed25519 / XEdDSA ===   signatures vs curve25519-js
=== WAProto ===            Message/HistorySync, both directions
=== history / media ===    decrypt/inflate/parse + CDN crypto
=== Signal / message ===   libsignal interop (with BAILEYS_DIR)
=== group sender keys ===  Baileys GroupCipher interop
=== media upload ===       Baileys encryptedStream() interop
```

Regenerate vectors after a Baileys bump:

```bash
BAILEYS_DIR=/path/to/node_modules/@whiskeysockets/baileys \
  ./qt/tests/run_tests.sh --regen
```

---

## What works, what doesn't

**Historical legacy proxy client (not the Symbian target):** QR display, chat list, message list, text send,
API key, delta sync. No direct protocol, media, group admin, contacts, search or
presence endpoints in the minimal UI.

**Experimental host direct client:** implements portions of WebSocket, Noise,
Signal messaging, history, group administration, media and credential storage.
E2EE QR pairing is implemented experimentally; the complete Qt flow and a live
connection have not been verified, and hosted pairing is unsupported.
Signal identities are pinned per device on first use, but first use is not
independently verified and there is no identity-change approval UI. Credentials
from older experimental versions are refused rather than silently migrated.
Noise certificate signatures and static-key binding are checked, but certificate
validity dates and live-server compatibility still need testing. Missing: app state
(mute/pin/archive), communities, presence privacy, USync device lists, media
thumbnails. See [`../QT_PORT.md`](../QT_PORT.md) §3 and §6.
