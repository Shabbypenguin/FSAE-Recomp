#pragma once

// The two diagnostics every layer is allowed to reach for, split out of runtime_internal.hpp so a
// pure model (ntr::Rtc and friends) can report a violated invariant without pulling in RecompNDS --
// and with it ntr/recomp.h and melonDS's GPU.h, neither of which exists in the ROM-free test build.
// runtime.cpp defines both; the ROM-free test target gets runtime/tests/diag_stub.cpp instead.

namespace ntr {

[[noreturn]] void fatal(const char* fmt, ...);
void log(const char* fmt, ...);

}  // namespace ntr
