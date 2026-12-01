// The Symbian GCCE build compiles .c files in C90 mode by default, while the
// vendored QR generator uses C99 for-loop declarations. Its public header
// supplies C linkage; compile the unchanged implementation as C++98 instead.
#include "../src/third_party/qrcodegen/qrcodegen.c"
