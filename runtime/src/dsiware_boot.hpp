#pragma once
#include <cstdint>
#include <vector>

#include "DSi.h"

namespace ntr {

// After melonDS's direct boot: what the DSi menu sets up for a title it launches (see dsiware_boot.cpp).
void setup_dsiware_boot(melonDS::DSi& n, const std::vector<uint8_t>& rom, uint8_t language);

}  // namespace ntr
