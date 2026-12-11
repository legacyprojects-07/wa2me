# Shared source manifest for the experimental direct-only Symbian application
# and its host C++98 link check. $$PWD here is this .pri's directory.
INCLUDEPATH += $$PWD/../src $$PWD/../src/direct $$PWD/../src/qt4compat
QT += declarative
RESOURCES += $$PWD/qml.qrc

HEADERS += \
    $$PWD/mainwindow.h \
    $$PWD/../src/models.h \
    $$PWD/../src/qt4compat/json.h \
    $$PWD/../src/qt4compat/qt4compat.h \
    $$PWD/../src/qt4compat/websocket.h \
    $$PWD/../src/qt4compat/qrwidget.h \
    $$PWD/../src/third_party/qrcodegen/qrcodegen.h \
    $$PWD/../src/direct/compat.h \
    $$PWD/../src/direct/callable.h \
    $$PWD/../src/direct/wa_tokens.h \
    $$PWD/../src/direct/binary_node.h \
    $$PWD/../src/direct/inflate.h \
    $$PWD/../src/direct/sha256.h \
    $$PWD/../src/direct/x25519.h \
    $$PWD/../src/direct/aes_gcm.h \
    $$PWD/../src/direct/proto_min.h \
    $$PWD/../src/direct/noise.h \
    $$PWD/../src/direct/ed25519.h \
    $$PWD/../src/direct/signal.h \
    $$PWD/../src/direct/sender_key.h \
    $$PWD/../src/direct/wa_proto.h \
    $$PWD/../src/direct/media_crypto.h \
    $$PWD/../src/direct/media_upload.h \
    $$PWD/../src/direct/wa_history.h \
    $$PWD/../src/direct/wa_message.h \
    $$PWD/../src/direct/pairing.h \
    $$PWD/../src/direct/whatsapp_direct.h

SOURCES += \
    $$PWD/main.cpp \
    $$PWD/mainwindow.cpp \
    $$PWD/../src/qt4compat/json.cpp \
    $$PWD/../src/qt4compat/qt4compat.cpp \
    $$PWD/../src/qt4compat/websocket.cpp \
    $$PWD/../src/qt4compat/qrwidget.cpp \
    $$PWD/qrcodegen_cpp.cpp \
    $$PWD/../src/direct/binary_node.cpp \
    $$PWD/../src/direct/inflate.cpp \
    $$PWD/../src/direct/sha256.cpp \
    $$PWD/../src/direct/x25519.cpp \
    $$PWD/../src/direct/aes_gcm.cpp \
    $$PWD/../src/direct/proto_min.cpp \
    $$PWD/../src/direct/noise.cpp \
    $$PWD/../src/direct/ed25519.cpp \
    $$PWD/../src/direct/signal.cpp \
    $$PWD/../src/direct/sender_key.cpp \
    $$PWD/../src/direct/wa_proto.cpp \
    $$PWD/../src/direct/media_crypto.cpp \
    $$PWD/../src/direct/media_upload.cpp \
    $$PWD/../src/direct/wa_history.cpp \
    $$PWD/../src/direct/wa_message.cpp \
    $$PWD/../src/direct/pairing.cpp \
    $$PWD/../src/direct/whatsapp_direct.cpp
