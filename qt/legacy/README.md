# GCCE 4.4.1 legacy client

> **SUPERSEDED — historical reference only.** This is the old **proxy**
> client (talks to the Node backend over REST). The requested solution is
> the **direct** client in `../src/` + `../symbian/`, which now builds
> with GCCE 4.4.1 (see [`../../HANDOVER.md`](../../HANDOVER.md) and
> [`../SYMBIAN.md`](../SYMBIAN.md)). The Symbian qmake profile never
> builds this directory. Keep it for reference; do not extend it.

This directory is a historical **Symbian build** of OpenKnot for Qt SDK 1.2.1 /
Symbian3Qt474. It targets the bundled `arm.v5.*.gcce4_4_1` toolchain and
Qt 4.7.4, with no compiler or SDK installation beyond what the kit already
contains.

## What it is

A small, real Qt 4.7.4 application written in plain C++98. It connects to the
existing Node backend (`index.js`) over its REST API:

- `/health`, `/qr` and `/qr-image` for connection/QR status
- `/chats` and `/messages/:jid` for the chat and message lists
- `/send` for text messages
- `/sync` for periodic delta polling
- `X-API-Key` authentication when the backend requires it
- the Qt 4 `QJson*` shim in `../src/qt4compat/json.{h,cpp}`

The UI has backend/API-key fields, QR display, chat list, plain-text message
view, message composer, status/log panes and a 10-second sync timer.

## What it deliberately is not

The full direct-mode protocol core in `../src/` uses C++11 (`nullptr`, lambdas,
range-for, `auto`, `enum class`, member initialisers, …). GCCE 4.4.1 cannot
compile it. Rather than trying to pretend the stock kit can, `openknot.pro`
excludes those sources in its `symbian{}` branch and builds this proxy-only
client instead. Therefore:

- `--direct` and `--creds` are rejected with a clear message;
- credentials, Signal/Noise/BinaryNode and WebSocket code are not linked;
- media, group administration, contacts, presence and search endpoints are not
  exposed in this minimal device UI;
- the Node backend remains required.

## Source set compiled by the Symbian qmake project

```
legacy/compat.h       C++98 build gate (rejects -std=gnu++0x/C++11)
legacy/apiclient.*    QNetworkAccessManager REST client, signal/slot only
legacy/mainwindow.*   Qt Widgets UI, no functor connects
legacy/main.cpp        argv parsing and application startup
../src/models.h        Chat / Message structs (C++98)
../src/qt4compat/json.{h,cpp}  QJson* for Qt 4.7.4 (C++98)
```

`../src/qt4compat/qt4compat.cpp`, `../src/qt4compat/websocket.*`, `../src/api_client.*`,
`../src/mainwindow.*` and `../src/direct/*` are **not** part of this build.

## C++98 rules

GCCE 4.4.1 supports `auto`, `decltype`, variadic templates and scoped enums
only as experimental C++0x features, and it has no `nullptr`, lambdas,
range-for, `constexpr`, template aliases or non-static data member initialisers.
The legacy sources avoid all C++11 syntax and library types. Use:

- `0` / `NULL` instead of `nullptr`
- explicit constructors and constructor initialiser lists instead of NSDMI
- named functor classes or Qt slots instead of lambdas
- iterator/index loops instead of range-for
- `typedef` instead of `using X = ...`
- `QObject` signal/slot connections instead of functor `connect()`

`qt/tests/gcce441_check.sh` enforces these rules and syntax-checks this source
set with `-std=gnu++98` against real Qt 4.7.4 headers when available.

## Build

Use the bundled *Symbian Device* kit. It is expected to invoke:

```
sbs -c arm.v5.udeb.gcce4_4_1   # debug
sbs -c arm.v5.urel.gcce4_4_1   # release
```

From the SDK command line:

```
qmake -spec symbian-sbsv2 qt/openknot.pro
make debug-gcce
```

After any toolchain/project change, delete the Qt Creator shadow build directory
and run qmake again. See [`../SYMBIAN.md`](../SYMBIAN.md) for the exact clean
build procedure and how to read the log.

On a phone, `http://127.0.0.1:3000` is the phone itself, not the PC. Start the
Node backend on the PC and enter its LAN address (for example
`http://192.168.1.10:3000`) in the Backend field or pass `--url`.
