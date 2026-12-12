// The Symbian GCCE build compiles .c files in C90 mode by default, while the
// vendored QR generator uses C99 for-loop declarations. Its public header
// supplies C linkage; compile the unchanged implementation as C++98 instead.
// Older C++ stdint headers may hide the C99 limit macros unless requested.
#ifndef __STDC_LIMIT_MACROS
#define __STDC_LIMIT_MACROS
#endif
#include <stddef.h>
#include <stdint.h>
// Some Symbian SDK headers still omit these limits in C++ mode. size_t is an
// unsigned type and int16_t is exactly 16 bits when provided by stdint.h.
#ifndef SIZE_MAX
#define SIZE_MAX ((size_t)-1)
#endif
#ifndef INT16_MAX
#define INT16_MAX 32767
#endif
#include "../src/third_party/qrcodegen/qrcodegen.c"
