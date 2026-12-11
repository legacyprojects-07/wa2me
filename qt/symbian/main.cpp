// Direct-only Qt Quick 1 application for the experimental Symbian target.
#include <QApplication>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QDeclarativeView>
#include <QDeclarativeError>
#include <QDebug>
#include <QStringList>
#include <QFile>
#include <QDir>
#include <QMessageBox>
#include "mainwindow.h"

int main(int argc, char **argv) {
    QApplication app(argc, argv);
#ifdef Q_WS_S60
    // Enable partial-screen keyboard mode (S^3) as requested.
    // The QML component handles the input panel, but the system bar/keyboard overlay
    // is now managed via QML anchors (bottom: composer.top) to avoid hiding elements.
    QApplication::setAttribute(Qt::AA_S60DisablePartialScreenInputMode, false);
#endif
    QApplication::setApplicationName("openknot-qt");
    QString credentialsPath;
    const QStringList args = QApplication::arguments();
    for (int i = 1; i < args.size(); ++i)
        if (args.at(i) == "--creds" && i + 1 < args.size()) credentialsPath = args.at(++i);
    
    // Symbilinklog.txt feature: Ensure directory exists and clear/start log
    QString logPath = QDir::homePath() + "/.openknot-qt/symbilinklog.txt";
    QDir().mkpath(QDir::homePath() + "/.openknot-qt");
    QFile logFile(logPath);
    if (logFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        logFile.write("[direct] Application started\n");
        logFile.close();
    }

    QDeclarativeView view;
    PairingImageProvider *provider = new PairingImageProvider;
    DirectWindow controller(provider);

    view.engine()->addImageProvider(QLatin1String("pairing"), provider);
    view.rootContext()->setContextProperty("bridge", &controller);
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
    if (view.status() == QDeclarativeView::Error) {
        // Never fail silently: log every QML error to symbilinklog.txt AND
        // show it on screen so a bad QML document is visible on the device.
        QString msg = "QML failed to load:\n";
        foreach (const QDeclarativeError &error, view.errors()) {
            qWarning() << error.toString();
            msg += error.toString() + "\n";
        }
        QFile errLog(logPath);
        if (errLog.open(QIODevice::Append | QIODevice::Text)) {
            errLog.write(msg.toUtf8());
            errLog.close();
        }
        QMessageBox::critical(0, "SymbiLink - QML Error", msg);
        return 1;
    }
    view.setWindowTitle("SymbiLink Direct");
#ifdef Q_WS_S60
    // Let the platform select the initial size/orientation. Forcing portrait
    // dimensions here can race the initial landscape layout on a phone.
    view.showMaximized();
#else
    view.resize(360, 640);
    view.show();
#endif
    controller.start(credentialsPath);
    return app.exec();
}

