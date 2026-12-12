#pragma once
// Build gate for the GCCE 4.4.1 / Qt 4.7.4 legacy sources.
//
// The bundled Symbian toolchain is GCC 4.4.1 with experimental C++0x support
// only. It does not implement nullptr, lambdas, range-for, constexpr, alias
// templates or non-static data member initialisers, and the SDK's STLport is
// not a C++11 standard library. Everything under qt/legacy/ therefore has to
// stay plain C++98.
//
// OPENKNOT_SYMBIAN_LEGACY is defined by the symbian{} branch of openknot.pro
// and by the host syntax check. The checks below catch an accidental C++11
// qmake flag before the compiler reaches a confusing Qt/moc error.

#if defined(OPENKNOT_SYMBIAN_LEGACY)
#  if defined(__GXX_EXPERIMENTAL_CXX0X__) || \
      (defined(__cplusplus) && __cplusplus > 199711L)
#    error "The GCCE 4.4.1 legacy build must be compiled as C++98. Remove -std=gnu++0x/-std=c++11 and re-run qmake (see qt/SYMBIAN.md)."
#  endif
#  if defined(__GNUC__) && !defined(__clang__) && \
      (__GNUC__ < 4 || (__GNUC__ == 4 && __GNUC_MINOR__ < 4))
#    error "The GCCE 4.4.1 legacy build needs at least GCC 4.4."
#  endif
#endif

// The legacy build talks to the Node backend over HTTP; direct WhatsApp Web
// mode needs the full C++11 protocol core and is not part of this binary.
#define OPENKNOT_LEGACY_PROXY_ONLY 1
