// The ARM7 core's part of a rollback state (Arm7Core::save/load), apart so runtime_internal.hpp's State can hold it.
#pragma once

#include <cstdint>
#include <vector>

#include "fiber.hpp"
#include "ntr/recomp.h"

namespace ntr {

struct Arm7Saved {
    bool started = false;
    NtrCpu cpu{};
    uint32_t bank_usr[2]{}, bank_fiq[8]{}, bank_svc[3]{}, bank_abt[3]{}, bank_irq[3]{}, bank_und[3]{}, fiq_usr[5]{};
    struct FiberState {
        Fiber* fiber = nullptr;
        uint32_t start_pc = 0;
        bool alive = false, saved = false;
        uint32_t lr_depth = 0;
        std::vector<uint32_t> lr_ring;
        FiberImage image;
    };
    std::vector<FiberState> fibers;
    uint32_t current_fiber = 0;
};

}  // namespace ntr
