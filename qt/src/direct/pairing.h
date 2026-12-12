#pragma once
// Qt-free, C++98 implementation of the E2EE pair-success exchange.
// Hosted identities are rejected until their evolving protocol is supported.
#include "binary_node.h"
#include <stdint.h>
#include <string>
#include <vector>

namespace wa { namespace pairing {
typedef std::vector<uint8_t> Bytes;
struct Result {
    std::string jid;
    Bytes account;             // signed identity including account signature key
    BinaryNode reply;          // pair-device-sign without account signature key
};
// Recheck stored account and device signatures after loading credentials.
bool validateAccount(const Bytes &account, const Bytes &identityPublic);
// On failure, leaves `out` empty. No unauthenticated account data is returned.
bool configure(const BinaryNode &iq, const Bytes &advSecret, const Bytes &identityPrivate,
               const Bytes &identityPublic, Result &out, std::string &error);
} }
