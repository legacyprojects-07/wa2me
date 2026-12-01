# qmake project for the Symbian Qt 4.7 toolchain (CMake is not an option there).
#
# The direct-only GCCE 4.4.1 target is experimental and not device-validated.
# Default builds fail closed. Opt in only for SDK build investigation.
# See qt/SYMBIAN.md for status. Non-Symbian host builds remain available.

TEMPLATE = app
TARGET   = openknot-qt
QT      += core gui network

CONFIG  += warn_on
CONFIG  -= app_bundle
CONFIG  -= qtquick

symbian {
    # This is a build experiment, not a production-ready client. The exact SDK
    # must provide TRandom::SecureRandomL and random.lib; no weak RNG fallback.
    !contains(CONFIG, openknot_experimental_symbian) {
        error("Direct Symbian client is not ready for GCCE 4.4.1; proxy build disabled. See qt/SYMBIAN.md.")
    }
    message("Experimental direct-only Symbian target: SDK, CSPRNG and device are unverified")
    TARGET = openknotdirect
    VERSION = 0.1.0
    # Unprotected development UID only; replace before distribution. Its value
    # determines the private data directory, so changing it needs migration.
    TARGET.UID3 = 0xE2B4A907
    TARGET.CAPABILITY = NetworkServices
    CONFIG += stl exceptions
    # The direct core throws on entropy/storage failures; do not build it with
    # the SDK's C++ exception support disabled.
    QMAKE_CXXFLAGS.GCCE += -fexceptions
    LIBS += -lrandom
    include(symbian/direct_sources.pri)
} else {
    # Full client: C++11 sources, Qt 4.7 compatibility shims, and the direct
    # WhatsApp Web protocol core. Not used by the GCCE 4.4.1 Symbian build.
    # gnu++0x (not c++0x) keeps old libstdc++ <cwchar> declarations visible.
    QMAKE_CXXFLAGS += -std=gnu++0x

    INCLUDEPATH += src src/direct src/qt4compat

    HEADERS += \
        src/models.h \
        src/api_client.h \
        src/mainwindow.h \
        src/qt4compat/json.h \
        src/qt4compat/qt4compat.h \
        src/qt4compat/websocket.h \
        src/qt4compat/qrwidget.h \
        src/third_party/qrcodegen/qrcodegen.h \
        src/direct/compat.h \
        src/direct/callable.h \
        src/direct/wa_tokens.h \
        src/direct/binary_node.h \
        src/direct/inflate.h \
        src/direct/sha256.h \
        src/direct/x25519.h \
        src/direct/aes_gcm.h \
        src/direct/proto_min.h \
        src/direct/noise.h \
        src/direct/ed25519.h \
        src/direct/signal.h \
        src/direct/sender_key.h \
        src/direct/wa_proto.h \
        src/direct/media_crypto.h \
        src/direct/media_upload.h \
        src/direct/wa_history.h \
        src/direct/wa_message.h \
        src/direct/pairing.h \
        src/direct/whatsapp_direct.h

    SOURCES += \
        src/main.cpp \
        src/api_client.cpp \
        src/mainwindow.cpp \
        src/qt4compat/json.cpp \
        src/qt4compat/qt4compat.cpp \
        src/qt4compat/websocket.cpp \
        src/qt4compat/qrwidget.cpp \
        src/third_party/qrcodegen/qrcodegen.c \
        src/direct/binary_node.cpp \
        src/direct/inflate.cpp \
        src/direct/sha256.cpp \
        src/direct/x25519.cpp \
        src/direct/aes_gcm.cpp \
        src/direct/proto_min.cpp \
        src/direct/noise.cpp \
        src/direct/ed25519.cpp \
        src/direct/signal.cpp \
        src/direct/sender_key.cpp \
        src/direct/wa_proto.cpp \
        src/direct/media_crypto.cpp \
        src/direct/media_upload.cpp \
        src/direct/wa_history.cpp \
        src/direct/wa_message.cpp \
        src/direct/pairing.cpp \
        src/direct/whatsapp_direct.cpp
}
