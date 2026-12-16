#include "desync_blocks.hpp"

#include <algorithm>
#include <cstdio>
#include <vector>

int main() {
    const auto usa = kq9e::net::build_desync_blocks(false);
    const auto europe = kq9e::net::build_desync_blocks(true);

    constexpr kq9e::net::BlockRun usa_exclusions[] = {
        {4152, 1}, {4936, 1}, {5391, 5}, {5455, 5}, {5986, 2}, {6051, 1},
    };
    constexpr kq9e::net::BlockRun eu_exclusions[] = {
        {4867, 1}, {4936, 1}, {5391, 5}, {5455, 5}, {5986, 1}, {6051, 1},
    };
    auto expected = [](const auto& exclusions) {
        std::vector<uint16_t> blocks;
        for (const kq9e::net::BlockRun& run : kq9e::net::kDesyncBlockRuns) {
            for (uint32_t block = run.first; block < uint32_t(run.first) + run.count; ++block) {
                bool excluded = false;
                for (const kq9e::net::BlockRun& mask : exclusions)
                    excluded |= block >= mask.first && block < uint32_t(mask.first) + mask.count;
                excluded |= block == 8489;
                if (!excluded) blocks.push_back(static_cast<uint16_t>(block));
            }
        }
        return blocks;
    };

    const auto expected_usa = expected(usa_exclusions);
    const auto expected_eu = expected(eu_exclusions);
    if (usa.size() != 507 || kq9e::net::desync_blocks_checksum(usa) != 0xBC690DCBu ||
        usa != expected_usa) {
        std::fprintf(stderr, "USA block set changed: count=%zu checksum=%08x expected count=%zu checksum=bc690dcb\n",
                     usa.size(), kq9e::net::desync_blocks_checksum(usa), expected_usa.size());
        return 1;
    }
    if (europe.size() != 508 || kq9e::net::desync_blocks_checksum(europe) != 0x43AA2383u ||
        europe != expected_eu) {
        std::fprintf(stderr, "EU block set changed: count=%zu checksum=%08x expected count=%zu checksum=43aa2383\n",
                     europe.size(), kq9e::net::desync_blocks_checksum(europe), expected_eu.size());
        return 1;
    }
    for (const auto& [list, exclusions] :
         {std::pair{&usa, std::vector<kq9e::net::BlockRun>(std::begin(usa_exclusions), std::end(usa_exclusions))},
          std::pair{&europe, std::vector<kq9e::net::BlockRun>(std::begin(eu_exclusions), std::end(eu_exclusions))}}) {
        for (const auto& run : exclusions)
            for (uint32_t block = run.first; block < uint32_t(run.first) + run.count; ++block)
                if (std::find(list->begin(), list->end(), block) != list->end()) {
                    std::fprintf(stderr, "excluded block %u is present\n", block);
                    return 1;
                }
    }
    if (std::find(usa.begin(), usa.end(), 8489) != usa.end() ||
        std::find(europe.begin(), europe.end(), 8489) != europe.end()) {
        std::fprintf(stderr, "block 8489 exclusion changed\n");
        return 1;
    }
    return 0;
}
