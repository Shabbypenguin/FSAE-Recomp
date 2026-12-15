// ntr::fatal / ntr::log for the ROM-free test build, where runtime.cpp (which normally defines
// them) is not compiled. Same contract: fatal prints and does not return.

#include "diag.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace ntr {

void fatal(const char* fmt, ...) {
    std::fputs("fatal: ", stderr);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
    std::abort();
}

void log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
}

}  // namespace ntr
