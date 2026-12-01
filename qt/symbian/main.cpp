// Direct-only entry point. The Symbian qmake target remains intentionally
// opt-in and unvalidated until SDK linking and device tests are completed.
#include <QApplication>
#include <QStringList>
#include "mainwindow.h"

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("openknot-qt");
    QString credentialsPath;
    const QStringList args = QApplication::arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args.at(i) == "--creds" && i + 1 < args.size()) credentialsPath = args.at(++i);
    }
    DirectWindow window;
    window.show();
    window.start(credentialsPath);
    return app.exec();
}
