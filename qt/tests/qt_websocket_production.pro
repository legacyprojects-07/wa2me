# Production configuration regression: do not define WA_DIRECT_TEST.
TEMPLATE = app
TARGET = qt_websocket_production
QT += core network
QT -= gui
CONFIG += console
CONFIG -= app_bundle
INCLUDEPATH += ../src ../src/direct ../src/qt4compat
SOURCES += test_qt_websocket_production.cpp test_qt_websocket_network.cpp \
    ../src/qt4compat/websocket.cpp ../src/direct/sha256.cpp
HEADERS += test_qt_websocket.h ../src/qt4compat/websocket.h
