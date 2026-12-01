#ifndef OPENKNOT_TEST_RANDOM_H
#define OPENKNOT_TEST_RANDOM_H
#include <e32base.h>
class TRandom {
public:
    static void SecureRandomL(TPtr8 &destination);
};
#endif
