# Host runtime tests for the actual Qt credentials and IQ callbacks.
# Not a Symbian target and not a live WhatsApp connection.
TEMPLATE = app
TARGET = qt_direct_runtime
QT += core network
QT -= gui
CONFIG += console
CONFIG -= app_bundle
DEFINES += WA_DIRECT_TEST
INCLUDEPATH += ../src ../src/direct ../src/qt4compat
SOURCES += test_qt_direct_runtime.cpp test_qt_websocket.cpp test_qt_websocket_network.cpp \
    ../src/qt4compat/json.cpp ../src/qt4compat/qt4compat.cpp ../src/qt4compat/websocket.cpp \
    ../src/direct/pairing.cpp ../src/direct/binary_node.cpp ../src/direct/inflate.cpp \
    ../src/direct/noise.cpp ../src/direct/proto_min.cpp ../src/direct/sha256.cpp \
    ../src/direct/x25519.cpp ../src/direct/aes_gcm.cpp ../src/direct/ed25519.cpp \
    ../src/direct/signal.cpp ../src/direct/wa_proto.cpp ../src/direct/media_crypto.cpp \
    ../src/direct/wa_history.cpp ../src/direct/wa_message.cpp ../src/direct/sender_key.cpp \
    ../src/direct/media_upload.cpp
HEADERS += test_qt_websocket.h test_qt_direct_events.h ../src/direct/whatsapp_direct.h ../src/qt4compat/qt4compat.h \
    ../src/qt4compat/websocket.h
