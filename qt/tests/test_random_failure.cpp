// Linux linker-wrap fault injection: unavailable and short-read RNG must fail.
#include "sha256.h"
#include <cstdio>
#include <cstring>
#include <stdexcept>

static int mode = 0;
extern "C" FILE *__real_fopen(const char *, const char *);
extern "C" FILE *__wrap_fopen(const char *path, const char *flags) {
    if (std::strcmp(path, "/dev/urandom") != 0 || mode == 0)
        return __real_fopen(path, flags);
    if (mode == 1) return 0;
    FILE *f = std::tmpfile();
    if (!f) return 0;
    std::fputc(1, f);
    std::rewind(f);
    return f;
}

int main() {
    if (wa::crypto::randomBytes(0).size() != 0) return 1;
    if (wa::crypto::randomBytes(32).size() != 32) return 2;
    for (mode = 1; mode <= 2; ++mode) {
        try { wa::crypto::randomBytes(32); return 3; }
        catch (const std::runtime_error &) {}
    }
    std::puts("Random source failure checks passed");
    return 0;
}
