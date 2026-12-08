#pragma once

// Project logging. LOG() is printf() when the build has somewhere to send the
// text (DS5_LOG=1: USB serial, UART or WAKE_DEBUG, set by CMakeLists.txt).
// Otherwise it compiles to nothing: no formatting work, no format strings in
// flash. The arguments sit inside sizeof, which the compiler type-checks but
// never evaluates, so a value read only for a log line raises no
// unused-variable warning. LOG arguments must therefore not have side effects.

#include <cstdio>

#ifndef DS5_LOG
#define DS5_LOG 0
#endif

#if DS5_LOG
#define LOG(...) printf(__VA_ARGS__)
#else
#define LOG(...) ((void) sizeof(printf(__VA_ARGS__)))
#endif
