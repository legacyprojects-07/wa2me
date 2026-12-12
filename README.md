# OpenKnot
### Deploy on Render (free)

---

## Symbian / Qt direct client (this repo's active work)

The `qt/` tree is a **direct WhatsApp Web client for Symbian^3**
(Qt 4.7.4 + GCCE 4.4.1, no proxy). Current state:

- ✅ GCCE 4.4.1 debug build succeeds end-to-end (0 errors, SIS self-signed)
- ✅ Genuine Qt Quick 1 / `com.nokia.symbian 1.1` UI (chat list, chat
  bubbles, More/Settings screens)
- ✅ Silent launch failure root-caused and fixed (`Page.title` does not
  exist in QQC 1.1); QML startup errors now shown on screen + logged to
  `symbilinklog.txt`
- ⚠️ Not yet verified on a live device or live WhatsApp — deploy needs
  the phone connected

**Handing this repo to another agent? Read [`HANDOVER.md`](HANDOVER.md)
first**, then [`qt/SYMBIAN.md`](qt/SYMBIAN.md) (deep status) and
[`QT_PORT.md`](QT_PORT.md) (port design).

---

1. Push to GitHub
2. [render.com](https://render.com) → **New** → **Blueprint** → connect repo
3. Render auto-creates a PostgreSQL database + web service
4. Open `https://your-app.onrender.com/qr-image` → scan QR
#### Based on baileys, Baileys is a library which connects directly to WA WEB SOCKETS. NO 3rd party service involved while connecting to WhatsApp.
##### This project is review coded, I have tried my best to improve it still there might be some bugs/quirks. 
###### Enjoy!
