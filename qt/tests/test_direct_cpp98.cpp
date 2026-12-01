// C++98 caller tests for the converted Noise and BinaryNode APIs.
#include "noise.h"
#include "binary_node.h"
#include <cstdio>
#include <vector>

struct Collector {
    std::vector<wa::noise::Bytes> *frames;
    explicit Collector(std::vector<wa::noise::Bytes> *p) : frames(p) {}
    void operator()(const wa::noise::Bytes &frame) { frames->push_back(frame); }
};

int main() {
    wa::BinaryNode node("message");
    node.setAttr("id", "123");
    node.setAttr("id", "456");
    node.addChild(wa::BinaryNode("body").setText("123"));
    wa::binary::DecodeResult decoded = wa::binary::decode(wa::binary::encode(node));
    if (!decoded.ok || decoded.node.attrOr("id") != "456" ||
        !decoded.node.child("body") || decoded.node.child("body")->text != "123") return 1;
    decoded.node.removeAttr("id");
    if (decoded.node.hasAttr("id")) return 2;

    // A BINARY_32 length of 0xffffffff must be rejected, including on
    // 32-bit size_t where addition-based bounds checks can wrap.
    const unsigned char badBytes[] = {0, 248, 2, 19, 254, 255, 255, 255, 255};
    wa::binary::DecodeResult bad = wa::binary::decode(badBytes, sizeof(badBytes));
    if (bad.ok) return 5;
    wa::BinaryNode empty("message");
    empty.setBytes(std::vector<uint8_t>());
    if (!wa::binary::decode(wa::binary::encode(empty)).ok) return 6;

    wa::noise::Bytes key(32, 0);
    wa::noise::NoiseHandler noise(key, key);
    wa::noise::Bytes part;
    part.push_back(0); part.push_back(0);
    std::vector<wa::noise::Bytes> frames;
    noise.decodeFrames(part, Collector(&frames));
    if (!frames.empty()) return 3;
    part.clear(); part.push_back(1); part.push_back(42);
    noise.decodeFrames(part, Collector(&frames));
    if (frames.size() != 1 || frames[0].size() != 1 || frames[0][0] != 42) return 4;
    std::puts("C++98 BinaryNode and Noise caller tests passed");
    return 0;
}
