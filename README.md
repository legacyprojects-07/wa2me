# OpenKnot
### Deploy on Render (free)

1. Push to GitHub
2. [render.com](https://render.com) → **New** → **Blueprint** → connect repo
3. Render auto-creates a PostgreSQL database + web service
4. Open `https://your-app.onrender.com/qr-image` → scan QR

#### Based on baileys, Baileys is a library which connects directly to WA WEB SOCKETS. NO 3rd party service involved while connecting to WhatsApp.

---

## Qt client (`qt/`)

**Symbian direct mode is not ready yet.** The desired target is direct
WhatsApp Web using GCCE 4.4.1 / Qt 4.7.4 without a proxy. The protocol core
and direct-only UI pass host C++98 checks, but have not been built with the
actual SDK. Symbian qmake is blocked by default; an opt-in experimental direct
build target is available for SDK investigation, not release or deployment. See [`qt/SYMBIAN.md`](qt/SYMBIAN.md).

The full client can be built for a host with a C++11 compiler and can run in
direct mode; that is not a device build. See [`QT_PORT.md`](QT_PORT.md).

### Full host client and tests

```bash
cmake -S qt -B build/qt && cmake --build build/qt
./build/qt/openknot-qt --url http://127.0.0.1:3000 --key $API_KEY   # proxy
./build/qt/openknot-qt --direct                                    # direct, host build only

./qt/tests/direct_cpp98_check.sh # converted direct core: C++98 objects + vector tests
./qt/tests/gcce441_check.sh    # fail-closed guard and historical legacy checks
./qt/tests/qt4_check.sh        # real Qt 4.7.4 headers, C++11 + legacy C++98 passes
./qt/tests/moc_check.sh        # moc-safe Qt 4 signal/slot declarations
./qt/tests/run_tests.sh        # Qt-free protocol core suites
BAILEYS_DIR=/path/to/@whiskeysockets/baileys ./qt/tests/run_tests.sh  # + interop
```

See [`qt/README.md`](qt/README.md) for the source layout and test details.

##### This project is review coded, I have tried my best to improve it still there might be some bugs/quirks.
###### Enjoy!
