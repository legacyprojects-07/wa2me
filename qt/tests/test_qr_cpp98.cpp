#include "qrcodegen.h"
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

int main(int argc, char **argv) {
    // Representative, synthetic payload; never use actual account secrets here.
    const std::string payload = "2@" + std::string(64, 'r') + "," + std::string(43, 'A') + "=," +
        std::string(43, 'B') + "=," + std::string(43, 'C') + "=";
    std::vector<uint8_t> temp(qrcodegen_BUFFER_LEN_MAX), code(qrcodegen_BUFFER_LEN_MAX);
    if (!qrcodegen_encodeText(payload.c_str(), &temp[0], &code[0], qrcodegen_Ecc_LOW,
            qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true)) return 1;
    const int size = qrcodegen_getSize(&code[0]);
    if (size < 21 || size > 177) return 2;
    if (argc > 1) {
        std::ofstream out(argv[1]);
        out << payload << '\n' << size << '\n';
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) out << (qrcodegen_getModule(&code[0], x, y) ? '1' : '0');
            out << '\n';
        }
        if (!out.good()) return 3;
    }
    std::string tooLong(3000, 'a');
    if (qrcodegen_encodeText(tooLong.c_str(), &temp[0], &code[0], qrcodegen_Ecc_LOW,
            qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true)) return 4;
    std::printf("QR encoder (C++98): PASS, %d modules\n", size);
    return 0;
}
