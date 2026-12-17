// On-disk layout derived from a base directory (no game data, no ROM).
#include "paths.hpp"
#include "kq9e_hooks.hpp"
#include "rom_region.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <array>

namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

int main() {
    const auto& usa_addresses = kq9e::kUsaGameAddresses;
    const auto& eu_addresses = kq9e::kEuropeGameAddresses;
    CHECK(usa_addresses.link_frame == 0x0212C518u);
    CHECK(eu_addresses.link_frame == 0x0212C538u);
    CHECK(usa_addresses.netplay.busy_flag == 0x02FFFF96u);
    CHECK(eu_addresses.netplay.busy_flag == 0x02FFFF96u);
    CHECK(usa_addresses.netplay.entity_pool_begin == 0x0212F870u);
    CHECK(eu_addresses.netplay.entity_pool_begin == 0x0212F890u);
    CHECK(usa_addresses.netplay.mask_ranges[0].end == 0x02134870u);
    CHECK(eu_addresses.netplay.mask_ranges[0].end == 0x02134890u);
    CHECK(usa_addresses.netplay.mask_ranges[1].begin == 0x0216EF9Cu);
    CHECK(eu_addresses.netplay.mask_ranges[1].begin == 0x0216EFBCu);
    CHECK(usa_addresses.netplay.mask_ranges[2].begin == 0x0212CC90u);
    CHECK(eu_addresses.netplay.mask_ranges[2].begin == 0x0212CCB0u);
    CHECK(usa_addresses.netplay.mask_ranges[3].begin == 0x02176218u);
    CHECK(eu_addresses.netplay.mask_ranges[3].begin == 0x02176238u);
    CHECK(usa_addresses.netplay.mask_ranges[4].begin == 0x0212C818u);
    CHECK(eu_addresses.netplay.mask_ranges[4].begin == 0x0212C838u);
    CHECK(usa_addresses.netplay.mask_ranges[5].begin == 0x0212E4E0u);
    CHECK(usa_addresses.netplay.mask_ranges[5].end == 0x0212E570u);
    CHECK(eu_addresses.netplay.mask_ranges[5].begin == 0x0212E500u);
    CHECK(eu_addresses.netplay.mask_ranges[5].end == 0x0212E590u);
    CHECK(eu_addresses.netplay.mask_ranges[5].begin == usa_addresses.netplay.mask_ranges[5].begin + 0x20u);
    CHECK(eu_addresses.netplay.mask_ranges[5].end == usa_addresses.netplay.mask_ranges[5].end + 0x20u);
    constexpr uint32_t usa_linked_list_pool = 0x0212E570u;
    constexpr uint32_t eu_linked_list_pool = 0x0212E590u;
    CHECK(usa_addresses.netplay.mask_ranges[5].end <= usa_linked_list_pool);
    CHECK(eu_addresses.netplay.mask_ranges[5].end <= eu_linked_list_pool);
    CHECK(kq9e::game_addresses_for_code("KQ9E").link_frame == usa_addresses.link_frame);
    CHECK(kq9e::game_addresses_for_code("KQ9V").link_frame == eu_addresses.link_frame);
    CHECK(eu_addresses.netplay.rbdbg_swap_slots[0] == 0);
    CHECK(eu_addresses.netplay.group_id == 0x00800602u);

    std::array<uint8_t, 16> header{};
    std::memcpy(header.data() + 0x0c, "KQ9E", 4);
    const auto* usa = kq9e::find_rom_region(header.data(), kq9e::kRomRegions[0].rom_size);
    CHECK(usa && std::strcmp(usa->name, "USA") == 0);
    std::memcpy(header.data() + 0x0c, "KQ9V", 4);
    const auto* europe = kq9e::find_rom_region(header.data(), kq9e::kRomRegions[1].rom_size);
    CHECK(europe && std::strcmp(europe->name, "Europe") == 0);
    CHECK(!kq9e::find_rom_region(header.data(), kq9e::kRomRegions[0].rom_size));
    std::memcpy(header.data() + 0x0c, "NOPE", 4);
    CHECK(!kq9e::find_rom_region(header.data(), kq9e::kRomRegions[0].rom_size));
    const fs::path base = fs::path("some") / "base" / "dir";
    const auto p = kq9e::app_paths(base);

    // Compare path objects (components), not stringified separators.
#if defined(_WIN32)
    const char* expected_module = "kq9e_game.dll";
#elif defined(__APPLE__)
    const char* expected_module = "libkq9e_game.dylib";
#else
    const char* expected_module = "libkq9e_game.so";
#endif
    CHECK(p.module == (base / "game" / expected_module));
    CHECK(p.rom == (base / "game" / "rom.nds"));
    CHECK(p.save == (base / "saves" / "kq9e.sav"));
    CHECK(p.settings == (base / "settings.ini"));

    // resolve_data_dir: CLI wins over env; env used when no CLI; install_base when neither; absolute when given absolute.
    {
        const fs::path install_base = fs::path("some") / "base" / "dir";
        const fs::path cli = fs::temp_directory_path() / "cli-data-root";
        const fs::path via_cli = kq9e::resolve_data_dir(install_base, &cli, "C:/env-data");
        CHECK(via_cli == fs::absolute(cli));
        CHECK(via_cli.is_absolute());

        const fs::path via_env = kq9e::resolve_data_dir(install_base, nullptr, "C:/env-data");
        CHECK(via_env == fs::absolute(fs::path("C:/env-data")));
        CHECK(via_env.is_absolute());

        const fs::path via_none = kq9e::resolve_data_dir(install_base, nullptr, "");
        CHECK(via_none == install_base);

        const fs::path empty_cli = fs::path();
        const fs::path via_empty_cli = kq9e::resolve_data_dir(install_base, &empty_cli, "");
        CHECK(via_empty_cli == install_base);
    }

    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::puts("all tests passed");
    return 0;
}
