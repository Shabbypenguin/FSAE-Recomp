#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <span>
#include <stdexcept>

#include "ntr/rom.hpp"
#include "recomp/recomp.hpp"

namespace recomp {

uint32_t Module::read32(uint32_t addr) const {
    if (!contains(addr, 4)) throw std::out_of_range("read32 outside module " + name);
    uint32_t v;
    std::memcpy(&v, data.data() + (addr - base), 4);
    return v;
}

uint16_t Module::read16(uint32_t addr) const {
    if (!contains(addr, 2)) throw std::out_of_range("read16 outside module " + name);
    uint16_t v;
    std::memcpy(&v, data.data() + (addr - base), 2);
    return v;
}

const Module* Program::find_module(int id) const {
    for (const Module& m : modules)
        if (m.id == id) return &m;
    return nullptr;
}

const Module* Program::module_by_name(const std::string& name) const {
    for (const Module& m : modules)
        if (m.name == name) return &m;
    return nullptr;
}

// DSi binaries (ARM9i, ARM7i: header 0x1C0 / 0x1D0 {rom offset, -, ram address, size}, modcrypt already removed): a
// 4-byte header, the blocks' data back to back, then one 16-byte TWL autoload entry {run address, size, static
// initialisers, bss size} per block at the very end. The entry count is the one that makes the sizes add up.
static std::vector<std::pair<uint32_t, std::vector<uint8_t>>> twl_blocks(std::span<const uint8_t> raw, size_t hdr) {
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> out;
    if (raw.size() < hdr + 16) return out;
    auto rd = [&](size_t o) { return uint32_t(raw[o]) | uint32_t(raw[o + 1]) << 8 | uint32_t(raw[o + 2]) << 16 | uint32_t(raw[o + 3]) << 24; };
    const uint32_t off = rd(hdr), size = rd(hdr + 12);
    if (size < 0x14 || uint64_t(off) + size > raw.size()) return out;
    for (uint32_t n = 1; n <= 4 && 4 + 16 * n <= size; n++) {
        uint64_t total = 4 + 16 * n;
        const uint32_t list = off + size - 16 * n;
        bool ok = true;
        for (uint32_t i = 0; i < n && ok; i++) {
            const uint32_t run = rd(list + 16 * i), sz = rd(list + 16 * i + 4);
            total += sz;
            ok = run >= 0x01000000 && run < 0x04000000 && sz < size;
        }
        if (!ok || total != size) continue;
        uint32_t data = off + 4;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t run = rd(list + 16 * i), sz = rd(list + 16 * i + 4);
            out.emplace_back(run, std::vector<uint8_t>(raw.begin() + data, raw.begin() + data + sz));
            data += sz;
        }
        return out;
    }
    return out;
}

Program load_program(const ntr::Rom& rom, bool arm7) {
    Program p;
    ntr::Arm9Image arm9 = rom.load_arm9();

    Module main;
    main.id = kModMain;
    main.name = "main";
    main.base = arm9.ram_addr;
    uint32_t static_size = arm9.params.autoload_start - arm9.ram_addr;
    main.data.assign(arm9.static_image.begin(), arm9.static_image.begin() + static_size);
    p.modules.push_back(std::move(main));

    for (const ntr::Autoload& a : arm9.autoloads) {
        Module m;
        // ITCM lives below main RAM; DTCM is placed by the game (0x027E0000 here).
        bool itcm = a.run_addr < 0x02000000;
        m.id = itcm ? kModItcm : kModDtcm;
        m.name = itcm ? "itcm" : "dtcm";
        m.base = a.run_addr;
        m.data = a.data;
        p.modules.push_back(std::move(m));
    }

    // DSi-enhanced/exclusive titles (unit code bit 1): the ARM9i binary, at header 0x1C0 {rom offset, -, ram address,
    // size}. It must already be decrypted (modcrypt) in the dump.
    if (const auto raw = rom.bytes(); raw.size() >= 0x1E0 && (raw[0x12] & 0x02)) {
        auto rd = [&](size_t o) { return uint32_t(raw[o]) | uint32_t(raw[o + 1]) << 8 | uint32_t(raw[o + 2]) << 16 | uint32_t(raw[o + 3]) << 24; };
        auto blocks = twl_blocks(raw, 0x1C0);
        if (blocks.size() == 1) {
            Module m;
            m.id = kModArm9i;
            m.name = "arm9i";
            m.base = blocks[0].first;
            m.data = std::move(blocks[0].second);
            p.modules.push_back(std::move(m));
        } else if (const uint32_t off = rd(0x1C0), size = rd(0x1CC); blocks.empty() && size >= 0x14 && uint64_t(off) + size <= raw.size()) {
            Module m;  // without that layout: as loaded
            m.id = kModArm9i;
            m.name = "arm9i";
            m.base = rd(0x1C8);
            m.data.assign(raw.begin() + off, raw.begin() + off + size);
            p.modules.push_back(std::move(m));
        }
    }

    if (arm7) {
        ntr::Arm9Image a7 = rom.load_arm7();
        Module st;
        st.id = kModArm7Static;
        st.name = "arm7s";
        st.base = a7.ram_addr;
        st.v4 = true;
        st.data.assign(a7.static_image.begin(), a7.static_image.begin() + (a7.params.autoload_start - a7.ram_addr));
        p.modules.push_back(std::move(st));
        if (a7.autoloads.size() > 1) throw std::runtime_error("ARM7: more than one autoload (not handled yet)");
        for (const ntr::Autoload& al : a7.autoloads) {
            Module m;
            m.id = kModArm7;
            m.name = "arm7";
            m.base = al.run_addr;
            m.v4 = true;
            m.data = al.data;
            p.modules.push_back(std::move(m));
        }
        if (const auto raw = rom.bytes(); raw.size() >= 0x1E0 && (raw[0x12] & 0x02)) {
            auto blocks = twl_blocks(raw, 0x1D0);
            if (blocks.size() > 4) throw std::runtime_error("ARM7i: too many blocks");
            for (size_t i = 0; i < blocks.size(); i++) {
                Module m;
                m.id = kModArm7iBase + int(i);
                m.name = "arm7i" + std::to_string(i);
                m.base = blocks[i].first;
                m.v4 = true;
                m.data = std::move(blocks[i].second);
                p.modules.push_back(std::move(m));
            }
        }
    }

    for (uint32_t i = 0; i < rom.overlays9().size(); i++) {
        ntr::Overlay ov = rom.load_overlay9(i);
        Module m;
        m.id = kModOverlayBase + int(ov.entry.id);
        char name[16];
        std::snprintf(name, sizeof name, "ov%03u", ov.entry.id);
        m.name = name;
        m.base = ov.entry.ram_addr;
        m.data = std::move(ov.data);
        p.modules.push_back(std::move(m));
    }
    return p;
}

static std::string trim(std::string s) {
    auto hash = s.find('#');
    if (hash != std::string::npos) s.erase(hash);
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

void load_regions(Program& program, const std::filesystem::path& dir) {
    std::ifstream f(dir / "regions.txt");
    std::string line;
    int lineno = 0, n = 0;
    while (f && std::getline(f, line)) {
        lineno++;
        line = trim(line);
        if (line.empty()) continue;
        std::istringstream ss(line);
        std::string name, src, addr, size, run, flag;
        ss >> name >> src >> addr >> size >> run;
        const Module* parent = program.module_by_name(src);
        if (!parent || run.empty())
            throw std::runtime_error("regions.txt:" + std::to_string(lineno) + ": expected '<name> <module> <addr> <size> <run_addr>'");
        Module m;
        m.id = kModRegionBase + n++;
        m.name = name;
        m.parent = parent->id;
        while (ss >> flag) {
            if (flag != "interpret") throw std::runtime_error("regions.txt:" + std::to_string(lineno) + ": unknown flag " + flag);
            m.interpret = true;
        }
        m.base = uint32_t(std::stoul(run, nullptr, 16));
        const uint32_t a = uint32_t(std::stoul(addr, nullptr, 16)), sz = uint32_t(std::stoul(size, nullptr, 16));
        if (!parent->contains(a, sz)) throw std::runtime_error("regions.txt:" + std::to_string(lineno) + ": source outside " + src);
        m.data.assign(parent->data.begin() + (a - parent->base), parent->data.begin() + (a - parent->base + sz));
        program.modules.push_back(std::move(m));
    }
}

Config load_config(const Program& program, const std::filesystem::path& dir) {
    Config cfg;

    std::string line;
    int lineno = 0;
    // functions.txt, then arm7.txt (ARM7 seeds, same format) when there is one.
    for (const char* file : {"functions.txt", "arm7.txt"}) {
    std::ifstream f(dir / file);
    if (!f) {
        if (std::string(file) == "arm7.txt") break;
        throw std::runtime_error("cannot open " + (dir / file).string());
    }
    const Module* module = nullptr;
    lineno = 0;
    while (std::getline(f, line)) {
        lineno++;
        line = trim(line);
        if (line.empty()) continue;
        if (line.front() == '[') {
            std::string name = line.substr(1, line.find(']') - 1);
            module = program.module_by_name(name);
            if (!module) throw std::runtime_error(std::string(file) + ":" + std::to_string(lineno) + ": unknown module " + name);
            continue;
        }
        if (!module) throw std::runtime_error(std::string(file) + ":" + std::to_string(lineno) + ": entry before module header");
        std::istringstream ss(line);
        std::string addr, size, mode, name, flag;
        ss >> addr >> size >> mode;
        FunctionSeed s;
        s.module = module->id;
        s.addr = uint32_t(std::stoul(addr, nullptr, 16));
        s.size = uint32_t(std::stoul(size, nullptr, 16));
        s.thumb = mode == "t";
        if (ss >> name && name != "-" && name[0] != '!') s.name = name;
        if (name == "!dsprot") s.dsprot = true;
        while (ss >> flag)
            if (flag == "!dsprot") s.dsprot = true;
        cfg.functions.push_back(std::move(s));
    }
    }

    std::ifstream h(dir / "hooks.txt");
    lineno = 0;
    while (h && std::getline(h, line)) {
        lineno++;
        line = trim(line);
        if (line.empty()) continue;
        std::istringstream ss(line);
        std::string mod, addr, kind, repl;
        ss >> mod >> addr >> kind >> repl;
        const Module* m = program.module_by_name(mod);
        if (!m || (kind != "replace" && kind != "before" && kind != "instead") || repl.empty())
            throw std::runtime_error("hooks.txt:" + std::to_string(lineno) +
                                     ": expected '<module> <addr> replace|before|instead <c_function>'");
        cfg.hooks.push_back({m->id, uint32_t(std::stoul(addr, nullptr, 16)), repl, kind == "before", kind == "instead"});
    }

    std::ifstream l(dir / "labels.txt");
    lineno = 0;
    while (l && std::getline(l, line)) {
        lineno++;
        line = trim(line);
        if (line.empty()) continue;
        std::istringstream ss(line);
        std::string mod, addr;
        ss >> mod >> addr;
        const Module* m = program.module_by_name(mod);
        if (!m || addr.empty()) throw std::runtime_error("labels.txt:" + std::to_string(lineno) + ": expected '<module> <addr>'");
        cfg.labels.push_back({m->id, uint32_t(std::stoul(addr, nullptr, 16))});
    }
    return cfg;
}

}  // namespace recomp
