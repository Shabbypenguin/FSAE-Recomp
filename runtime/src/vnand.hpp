// Virtual DSi NAND (eMMC) for DSiWare titles: no NAND dump or console keys needed.
// See vnand.cpp. melonDS opens it as a file (melon_platform.cpp, path kVirtualNandPath).
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace ntr::vnand {

inline constexpr const char* kVirtualNandPath = "ntr-virtual-nand";

// Sets up the NAND for the DSiWare title `rom` (the SRL as the console would hold it) with `save` as its
// public.sav (a blank formatted one is made if it is empty or the wrong size). False if `rom` is not DSiWare.
bool init(const std::vector<uint8_t>& rom, std::vector<uint8_t> save);

// Decrypts a retail DSi ROM's modcrypt areas in place (keys from the header, as melonDS does it). False if the ROM is
// not modcrypted or uses the debug key.
bool modcrypt_decrypt(std::vector<uint8_t>& rom);
bool active();

// The image as a file: the eMMC contents, encrypted as on a console, then the 0x40-byte no$gba footer.
uint64_t size();
void read(uint64_t offset, uint8_t* out, uint64_t len);
void write(uint64_t offset, const uint8_t* in, uint64_t len);

// public.sav: whether the game changed it since the last take_save(), and its current contents.
bool save_dirty();
std::vector<uint8_t> take_save();
const std::vector<uint8_t>& save_image();
void restore_save(const std::vector<uint8_t>& img, bool dirty);

enum class Region : uint8_t {
    Mbr = 0,
    BootGap,
    Vbr,
    Fat,
    Root,
    Dir,
    Save,
    App,
    Overlay,
    Other,
    Footer,
    Count
};

struct Stats {
    bool blank_save_created = false;
    uint32_t save_c0 = 0, save_n = 0;
    uint32_t app_c0 = 0, app_n = 0;
    uint64_t save_size = 0, app_size = 0;
    uint64_t read_calls = 0, write_calls = 0;
    uint64_t read_bytes = 0, write_bytes = 0;
    uint64_t read_sectors[static_cast<unsigned>(Region::Count)]{};
    uint64_t write_sectors[static_cast<unsigned>(Region::Count)]{};
    uint64_t read_overlay_hits = 0;
    uint64_t save_take_calls = 0;
    uint64_t save_bytes_taken = 0;
};

void set_stats_enabled(bool enabled) noexcept;
Stats get_stats() noexcept;
inline const char* region_name(Region r) noexcept {
    static constexpr const char* kNames[static_cast<unsigned>(Region::Count)] = {
        "mbr", "boot_gap", "vbr", "fat", "root", "dir", "save", "app", "overlay", "other", "footer"};
    const unsigned i = static_cast<unsigned>(r);
    return i < static_cast<unsigned>(Region::Count) ? kNames[i] : "other";
}

}  // namespace ntr::vnand
