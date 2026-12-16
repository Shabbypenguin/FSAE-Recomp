// [MODS] Stage A (and Stage C hook) mods/ folder scanner, NitroFS applicator, and deterministic mod hash.
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace kq9e::mods {

struct ModInfo {
    std::string id;        // folder name under mods/
    std::string name;      // mod.ini name or id
    std::string version;
    std::string author;
    int priority = 0;      // lower loads first, higher wins on conflict
    bool enabled = true;
    std::filesystem::path dir;
    std::map<std::string, std::filesystem::path> nitro_files;  // normalized NitroFS path -> host file path
    // [MODS] Stage C per-entry patches keyed by target archive NitroFS path.
    std::map<std::string, std::vector<std::pair<std::string, std::filesystem::path>>> entry_files;
};

struct ModSet {
    std::filesystem::path mods_dir;
    std::vector<ModInfo> mods;        // sorted in load order (ascending priority, id)
    std::vector<std::string> applied_paths;
    std::vector<std::string> unmatched_paths;
    uint64_t hash = 0;                // 0 = vanilla (no active NitroFS/entry patches)
    std::string summary = "vanilla";  // human-readable short label

    bool active() const { return hash != 0; }
};

// Resolves mods directory: explicit CLI path overrides KQ9E_MODS_DIR env var, then fallback default_dir.
std::filesystem::path resolve_mods_dir(const std::filesystem::path* cli_dir,
                                       const std::filesystem::path& default_dir);

// Scans mods_dir for mods, respecting optional mod.ini metadata and priority order.
ModSet scan_mods(const std::filesystem::path& mods_dir, bool include_disabled = false);

// [MODS] Persists enabled=true/false in <mod.dir>/mod.ini for in-app toggle UI.
bool set_mod_enabled(ModInfo& mod, bool enabled);

// Applies discovered mods to the in-memory ROM image (updating FAT, relocated TWL offsets, and HMAC digests),
// populates applied_paths/unmatched_paths/hash/summary, and logs status to stderr.
bool apply_mods(std::vector<uint8_t>& rom, ModSet& set, std::string* error_out = nullptr);

// Formats a 64-bit mod hash as 16 lowercase hex chars (or short 8-char tag).
std::string format_hash(uint64_t h, bool short_tag = false);

}  // namespace kq9e::mods
