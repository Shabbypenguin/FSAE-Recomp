#pragma once

#ifdef __PROSPERO__
#include <cstdint>
#include <ctime>
#include <unistd.h>

namespace kq9e::net {

/// Non-blocking PS5 seed mixer (avoids libc++ std::random_device / /dev/urandom).
inline uint64_t random_seed64() noexcept {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int local_anchor = 0;
    uint64_t x = static_cast<uint64_t>(ts.tv_nsec) ^
                 (static_cast<uint64_t>(ts.tv_sec) << 21) ^
                 (static_cast<uint64_t>(getpid()) << 32) ^
                 reinterpret_cast<uintptr_t>(&local_anchor);
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    x ^= (x >> 31);
    return x ? x : 0x9e3779b97f4a7c15ULL;
}

}  // namespace kq9e::net
#endif
