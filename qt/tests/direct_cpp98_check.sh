#!/usr/bin/env bash
# Incremental direct-port check, not a Symbian/device build validation.
# Compile the converted core as C++98, then exercise those exact objects with
# the existing host vector harnesses. CXX must support these warning options.
set -euo pipefail
cd "$(dirname "$0")/../.."
CXX=${CXX:-g++}
work=$(mktemp -d "${TMPDIR:-/tmp}/openknot-direct-cpp98.XXXXXX")
trap 'rm -rf "$work"' EXIT
for name in sha256 x25519 aes_gcm proto_min ed25519 inflate wa_proto binary_node media_crypto media_upload wa_history noise signal sender_key wa_message pairing; do
    "$CXX" -std=gnu++98 -Werror=c++11-extensions -Werror=c++14-extensions \
        -Werror=c++17-extensions -Iqt/src/direct -c "qt/src/direct/$name.cpp" -o "$work/$name.o"
done
"$CXX" -std=c++17 -Iqt/src/direct qt/tests/test_crypto.cpp "$work/sha256.o" "$work/x25519.o" "$work/aes_gcm.o" -o "$work/crypto"
"$CXX" -std=c++17 -Iqt/src/direct qt/tests/test_proto.cpp "$work/proto_min.o" -o "$work/proto"
"$CXX" -std=c++17 -Iqt/src/direct qt/tests/test_ed25519.cpp "$work/ed25519.o" "$work/x25519.o" "$work/sha256.o" -o "$work/ed25519"
"$CXX" -std=c++17 -Iqt/src/direct qt/tests/test_codec.cpp "$work/binary_node.o" "$work/inflate.o" -o "$work/codec"
"$CXX" -std=c++17 -Iqt/src/direct qt/tests/test_wa_proto.cpp "$work/wa_proto.o" "$work/proto_min.o" "$work/sha256.o" "$work/x25519.o" "$work/aes_gcm.o" -o "$work/wa_proto"
"$CXX" -std=c++17 -Iqt/src/direct qt/tests/test_history.cpp "$work/wa_history.o" "$work/media_crypto.o" "$work/wa_proto.o" "$work/binary_node.o" "$work/inflate.o" "$work/sha256.o" "$work/x25519.o" "$work/aes_gcm.o" "$work/proto_min.o" -o "$work/history"
"$CXX" -std=c++17 -Iqt/src/direct qt/tests/test_media.cpp "$work/media_upload.o" "$work/media_crypto.o" "$work/wa_proto.o" "$work/binary_node.o" "$work/inflate.o" "$work/sha256.o" "$work/x25519.o" "$work/aes_gcm.o" "$work/proto_min.o" -o "$work/media"
"$CXX" -std=c++17 -Iqt/src/direct qt/tests/test_noise.cpp "$work/noise.o" "$work/ed25519.o" "$work/sha256.o" "$work/x25519.o" "$work/aes_gcm.o" "$work/proto_min.o" -o "$work/noise"
"$CXX" -std=gnu++98 -Werror=c++11-extensions -Iqt/src/direct qt/tests/test_direct_cpp98.cpp "$work/noise.o" "$work/ed25519.o" "$work/binary_node.o" "$work/inflate.o" "$work/sha256.o" "$work/x25519.o" "$work/aes_gcm.o" "$work/proto_min.o" -o "$work/cpp98_api"
"$CXX" -std=gnu++98 -Werror=c++11-extensions -Iqt/src/direct qt/tests/test_noise_cert_cpp98.cpp "$work/noise.o" "$work/ed25519.o" "$work/sha256.o" "$work/x25519.o" "$work/aes_gcm.o" "$work/proto_min.o" -o "$work/noise_cert"
"$work/noise_cert"
"$CXX" -std=gnu++98 -Werror=c++11-extensions -Iqt/src/direct qt/tests/test_pairing_cpp98.cpp "$work/pairing.o" "$work/ed25519.o" "$work/sha256.o" "$work/x25519.o" "$work/proto_min.o" "$work/binary_node.o" "$work/inflate.o" -o "$work/pairing_test"
"$work/pairing_test"
"$CXX" -std=gnu++98 -Werror=c++11-extensions -Iqt/src/third_party/qrcodegen qt/tests/test_qr_cpp98.cpp qt/symbian/qrcodegen_cpp.cpp -o "$work/qr_test"
"$work/qr_test" "$work/qr_matrix"
# Simulate an older SDK stdint.h that supplies the types but omits the limits.
mkdir -p "$work/no-stdint-limits"
cat > "$work/no-stdint-limits/stdint.h" <<'EOF'
#ifndef OPENKNOT_TEST_STDINT_H
#define OPENKNOT_TEST_STDINT_H
#include_next <stdint.h>
#undef SIZE_MAX
#undef INT16_MAX
#endif
EOF
"$CXX" -std=gnu++98 -Werror=c++11-extensions -I"$work/no-stdint-limits" \
    -Iqt/src/third_party/qrcodegen qt/tests/test_qr_cpp98.cpp \
    qt/symbian/qrcodegen_cpp.cpp -o "$work/qr_no_limits"
"$work/qr_no_limits" "$work/qr_no_limits_matrix"
cmp "$work/qr_matrix" "$work/qr_no_limits_matrix"
if [[ -n ${QR_DECODER_DIR:-} ]]; then
    node qt/tests/verify_qr.mjs "$work/qr_matrix"
else
    echo 'Independent QR decode skipped (set QR_DECODER_DIR to enable).'
fi
# The real Symbian SDK is unavailable here. Compile the conditional adapter
# against a tiny fake API to exercise success, leave and short-output paths.
"$CXX" -std=gnu++98 -Werror=c++11-extensions -D__SYMBIAN32__ \
    -Iqt/tests/symbian_rng_stub -Iqt/src/direct qt/tests/test_symbian_random.cpp \
    qt/src/direct/sha256.cpp -o "$work/symbian_random_stub"
"$CXX" -std=gnu++98 -Werror=c++11-extensions -Iqt/src/direct qt/tests/test_callable_cpp98.cpp -o "$work/callbacks"
"$CXX" -std=gnu++98 -Werror=c++11-extensions -Iqt/src/direct qt/tests/test_signal_trust_cpp98.cpp "$work/sender_key.o" "$work/signal.o" "$work/ed25519.o" "$work/binary_node.o" "$work/inflate.o" "$work/sha256.o" "$work/x25519.o" "$work/aes_gcm.o" "$work/proto_min.o" -o "$work/signal_trust"
"$work/signal_trust"
"$work/callbacks"
"$work/symbian_random_stub"
"$work/cpp98_api"
if [[ $(uname -s) == Linux ]]; then
    "$CXX" -std=gnu++98 -Iqt/src/direct qt/tests/test_random_failure.cpp "$work/sha256.o" -Wl,--wrap=fopen -o "$work/random_failure"
    "$work/random_failure"
fi
"$CXX" -std=c++17 -Iqt/src/direct qt/tests/test_signal.cpp "$work/signal.o" "$work/ed25519.o" "$work/sha256.o" "$work/x25519.o" "$work/aes_gcm.o" "$work/proto_min.o" -o "$work/signal"
"$CXX" -std=c++17 -Iqt/src/direct qt/tests/test_sender_key.cpp "$work/sender_key.o" "$work/signal.o" "$work/ed25519.o" "$work/binary_node.o" "$work/inflate.o" "$work/sha256.o" "$work/x25519.o" "$work/aes_gcm.o" "$work/proto_min.o" -o "$work/sender_key"
"$CXX" -std=c++17 -Iqt/src/direct qt/tests/test_message.cpp "$work/wa_message.o" "$work/signal.o" "$work/ed25519.o" "$work/sender_key.o" "$work/wa_proto.o" "$work/binary_node.o" "$work/inflate.o" "$work/sha256.o" "$work/x25519.o" "$work/aes_gcm.o" "$work/proto_min.o" -o "$work/message"
"$work/message" qt/tests/message_vectors.txt "$work"
"$work/signal" qt/tests/signal_vectors.txt "$work/cpp_to_bob.txt"
"$work/sender_key" qt/tests/sender_key_vectors.txt "$work"
"$work/noise" qt/tests/noise_vectors.txt
"$work/history" qt/tests/history_vectors.txt
"$work/media" qt/tests/media_vectors.txt "$work"
"$work/codec" qt/tests/vectors.txt
"$work/wa_proto" qt/tests/wa_proto_vectors.txt
"$work/crypto" qt/tests/crypto_vectors.txt
"$work/proto" qt/tests/proto_vectors.txt
"$work/ed25519" qt/tests/sig_vectors.txt

# Exercise the actual C++98 objects through the bidirectional Node interop
# phases when a Baileys installation is supplied.
if [[ -n ${BAILEYS_DIR:-} ]]; then
    node qt/tests/pairing_interop.mjs generate "$work/pairing_fixture"
    "$work/pairing_test" "$work/pairing_fixture" "$work/pairing_output"
    node qt/tests/pairing_interop.mjs verify "$work/pairing_fixture" "$work/pairing_output"
    node qt/tests/verify_signal.mjs qt/tests/signal_vectors.txt "$work/cpp_to_bob.txt" "$work/js_reply.txt"
    "$work/signal" qt/tests/signal_vectors.txt "$work/cpp_to_bob.txt" "$work/js_reply.txt"
    node qt/tests/verify_message.mjs qt/tests/message_vectors.txt "$work"
    "$work/message" qt/tests/message_vectors.txt "$work" "$work"
    node qt/tests/verify_group.mjs qt/tests/sender_key_vectors.txt "$work"
    "$work/sender_key" qt/tests/sender_key_vectors.txt "$work" "$work"
    node qt/tests/verify_media.mjs qt/tests/media_vectors.txt "$work"
    "$work/media" qt/tests/media_vectors.txt "$work" "$work"
else
    echo 'Baileys interoperability skipped (set BAILEYS_DIR to enable).'
fi
