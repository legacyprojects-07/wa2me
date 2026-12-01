// OpenKnot Qt — GCCE 4.4.1 / Qt 4.7.4 legacy proxy entry point.
//
// The full direct-mode client uses C++11 and is not compiled by the Symbian
// qmake project. This binary talks to the existing Node backend (index.js)
// over its REST API and is plain C++98 so GCCE 4.4.1 can compile it.

#include <QApplication>
#include <QStringList>

#include <cstdio>

#include "compat.h"
#include "mainwindow.h"

namespace {

struct Options {
    QString baseUrl;
    QString apiKey;
    bool direct;
    bool help;
    bool version;

    Options()
        : direct(false), help(false), version(false) {
        baseUrl = "http://127.0.0.1:3000";
    }
};

QString usageText() {
    return QString(
        "Usage: openknot-qt [options]\n\n"
        "GCCE 4.4.1 legacy proxy client for OpenKnot. It connects to the Node\n"
        "backend's REST API; direct WhatsApp Web mode is not included in this\n"
        "build.\n\n"
        "Options:\n"
        "  -u, --url <url>    Backend base URL (default http://127.0.0.1:3000)\n"
        "  -k, --key <key>    Backend API key (X-API-Key)\n"
        "  -h, --help         Show this help\n"
        "  -v, --version      Show the version\n");
}

Options parseOptions(const QStringList &args) {
    Options out;
    for (int i = 1; i < args.size(); ++i) {
        QString arg = args.at(i);
        QString key = arg;
        QString value;
        const int eq = arg.indexOf('=');
        if (arg.startsWith("--") && eq > 0) {
            key = arg.left(eq);
            value = arg.mid(eq + 1);
        }

        const bool needsValue =
            key == "-u" || key == "--url" || key == "-k" || key == "--key";
        if (needsValue && value.isEmpty()) {
            if (i + 1 < args.size()) value = args.at(++i);
        }

        if (key == "-h" || key == "--help") out.help = true;
        else if (key == "-v" || key == "--version") out.version = true;
        else if (key == "--direct" || key == "--creds") out.direct = true;
        else if (key == "-u" || key == "--url") out.baseUrl = value;
        else if (key == "-k" || key == "--key") out.apiKey = value;
    }
    return out;
}

} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("openknot-qt");
    QApplication::setApplicationVersion("1.0.0-gcc441");

    const Options options = parseOptions(QApplication::arguments());
    if (options.help) {
        std::printf("%s", usageText().toLocal8Bit().constData());
        return 0;
    }
    if (options.version) {
        std::printf("openknot-qt %s\n",
                    qPrintable(QApplication::applicationVersion()));
        return 0;
    }
    if (options.direct) {
        std::fprintf(stderr,
                     "error: --direct/--creds belong to the full C++11 client and are not available in the GCCE 4.4.1 legacy proxy build.\n");
        return 2;
    }

    LegacyMainWindow window;
    window.show();
    window.start(options.baseUrl, options.apiKey);
    return app.exec();
}
