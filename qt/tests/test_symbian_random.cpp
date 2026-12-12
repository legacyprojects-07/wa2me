// Tests the Symbian adapter using a stub. This is NOT an SDK/device test.
#include "sha256.h"
#include <random.h>
#include <cstdio>
#include <stdexcept>

static int mode = 0;
static int calls = 0;
void TRandom::SecureRandomL(TPtr8 &dest) {
    ++calls;
    if (mode == 1) throw TInt(-1); // stand-in for a Symbian leave, incl. KErrNotSecure
    if (mode == 2) { dest.SetLength(0); return; }
    if (dest.Length() != dest.MaxLength()) throw TInt(-2);
    for (TInt i = 0; i < dest.Length(); ++i) dest.Ptr()[i] = TUint8((calls + i) & 255);
}

int main() {
    if (!wa::crypto::randomBytes(0).empty() || calls != 0) return 1;
    wa::crypto::Bytes bytes = wa::crypto::randomBytes(5000);
    if (calls != 2 || bytes.size() != 5000 || bytes[0] != 1 || bytes[4096] != 2) return 2;
    for (mode = 1; mode <= 2; ++mode) {
        try { wa::crypto::randomBytes(16); return 3; }
        catch (const std::runtime_error &) {}
    }
    std::puts("Symbian CSPRNG adapter stub tests passed (not a device test)");
    return 0;
}
