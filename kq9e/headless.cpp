// kq9e-headless: runs the recompiled Four Swords for a number of frames without a window, for testing.
//   kq9e-headless --rom game.nds --module libkq9e_game.so [--frames N] [--shot-every K] [--out DIR]
//                 [--script FILE] [--save FILE]
// Screenshots are PPM files (top screen above bottom). --script lines: "<frame> <keys>" where keys is "-" or
// buttons joined with '+' (A B SELECT START RIGHT LEFT UP DOWN R L X Y TOUCH:x,y), held until the next line.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <chrono>
#include <thread>

#include "kq9e_hooks.hpp"
#include "game_language.hpp"
#include "rom_region.hpp"
// [MODS] Stage A mods/ loader for headless testing.
#include "mods.hpp"
#include "wm_net.hpp"
#include "module_loader.hpp"
#include "ntr/recomp.h"
#include "ntr/rom.hpp"
#include "ntr/runtime.hpp"
#include "../runtime/src/vnand.hpp"


namespace {

int gain_env_percent(const char* name, int fallback) {
    const char* value = std::getenv(name);
    if (!value || !*value) return fallback;
    char* end = nullptr;
    const double parsed = std::strtod(value, &end);
    if (end == value || *end || !std::isfinite(parsed)) return fallback;
    return int(std::lround(std::clamp(parsed, 0.0, 1.0) * 100.0));
}

struct Step {
    uint32_t keys = 0;
    bool touch = false;
    int tx = 0, ty = 0;
};

// Returns true and sets `out` on a known button name; false on unknown (caller decides fatality).
bool key_bit(const std::string& n, uint32_t& out) {
    static const std::map<std::string, uint32_t> keys = {
        {"A", ntr::KeyA},         {"B", ntr::KeyB},       {"SELECT", ntr::KeySelect}, {"START", ntr::KeyStart},
        {"RIGHT", ntr::KeyRight}, {"LEFT", ntr::KeyLeft}, {"UP", ntr::KeyUp},         {"DOWN", ntr::KeyDown},
        {"R", ntr::KeyR},         {"L", ntr::KeyL},       {"X", ntr::KeyX},           {"Y", ntr::KeyY}};
    auto it = keys.find(n);
    if (it == keys.end()) return false;
    out = it->second;
    return true;
}
uint32_t key_bit_or_exit(const std::string& n) {
    uint32_t v = 0;
    if (!key_bit(n, v)) {
        std::fprintf(stderr, "unknown button %s\n", n.c_str());
        std::exit(2);
    }
    return v;
}

bool arm9i_is_plain(const std::vector<uint8_t>& rom) {
    if (rom.size() < 0x1D0) return false;
    auto read32 = [&](size_t off) {
        return uint32_t(rom[off]) | uint32_t(rom[off + 1]) << 8 |
               uint32_t(rom[off + 2]) << 16 | uint32_t(rom[off + 3]) << 24;
    };
    const uint32_t offset = read32(0x1C0), size = read32(0x1CC);
    if (size < 0x14 || uint64_t(offset) + size > rom.size()) return false;
    const uint32_t load = read32(offset + size - 16), load_size = read32(offset + size - 12);
    return uint64_t(load_size) + 0x14 == size && load >= 0x02000000 && load < 0x03000000;
}

std::map<uint64_t, Step> load_script(const std::string& path) {
    std::map<uint64_t, Step> steps;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream s(line);
        uint64_t f;
        std::string keys;
        if (!(s >> f)) continue;
        s >> keys;
        Step st;
        std::istringstream t(keys);
        std::string tok;
        while (std::getline(t, tok, '+')) {
            if (tok == "-" || tok.empty()) continue;
            if (tok.rfind("TOUCH:", 0) == 0) st.touch = std::sscanf(tok.c_str() + 6, "%d,%d", &st.tx, &st.ty) == 2;
            else st.keys |= key_bit_or_exit(tok);
        }
        steps[f] = st;
    }
    return steps;
}

// Parse one live input file's contents into a Step. Tokens are button names (same set as load_script),
// separated by spaces, commas or newlines; "-" (or an empty file) means no buttons held. TOUCH:x,y is kept
// intact even though it contains a comma. Returns false on a parse error (unknown button / bad TOUCH).
bool parse_input_text(const std::string& content, Step& out) {
    out = Step{};
    // Tokenise: commas split tokens unless we are inside a TOUCH: value.
    std::vector<std::string> toks;
    std::string cur;
    for (char c : content) {
        if (std::isspace((unsigned char)c)) {
            if (!cur.empty()) { toks.push_back(cur); cur.clear(); }
        } else if (c == ',') {
            if (cur.rfind("TOUCH:", 0) == 0) cur += c;
            else { if (!cur.empty()) { toks.push_back(cur); cur.clear(); } }
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) toks.push_back(cur);
    for (const std::string& tok : toks) {
        if (tok == "-" || tok.empty()) continue;
        if (tok.rfind("TOUCH:", 0) == 0) {
            int x = 0, y = 0;
            if (std::sscanf(tok.c_str() + 6, "%d,%d", &x, &y) != 2) return false;
            out.touch = true; out.tx = x; out.ty = y;
        } else {
            uint32_t b = 0;
            if (!key_bit(tok, b)) return false;
            out.keys |= b;
        }
    }
    // If no TOUCH token appeared, ensure touch=false (already default); if a TOUCH appeared, touch stays true.
    // A lone "-" already handled above.
    return true;
}

class HeadlessHost final : public ntr::Host {
public:
    uint64_t frames = 600, shot_every = 0, frame = 0;
    double target_fps = 0.0;  // 0 = uncapped (default); >0 = pace each frame to 1/target_fps s
    std::chrono::steady_clock::time_point frame_start_tp{};
    std::chrono::steady_clock::time_point pace_next{};
    bool pace_init = false;
    std::string out = ".";
    std::map<uint64_t, Step> script;
    std::string save_path;
    // Live input (--input-file): re-read each frame when the file changes.
    std::string input_file;
    uint64_t input_after = 0;          // 0 = live input from the start
    bool input_takeover_logged = false;
    Step input_state{};
    bool input_have_state = false;
    std::filesystem::file_time_type input_mtime{};
    std::uintmax_t input_size = 0;
    ntr::Runtime* rt = nullptr;

    // Rollback test (NTR_STATE_TEST=N,M[,R]): save the machine at frame N, record M frames of state hashes, load,
    // run them again and compare; R rounds (each one M frames later).
    struct StateTest {
        uint64_t n = 0, m = 0;
        int rounds = 1, round = 0;
        int phase = 0;  // 0 waiting, 1 recording, 2 replaying
        ntr::Runtime::StatePtr st;
        std::map<uint64_t, uint64_t> hashes;
        std::map<uint64_t, uint64_t> render_hashes;
        int mismatches = 0, render_mismatches = 0, first_bad = -1;
        double save_ms = 0, load_ms = 0;
        std::chrono::steady_clock::time_point load_t0;
    } test;

    static uint64_t frame_fb_hash(const ntr::Frame& f) {
        if (!f.top || !f.bottom) return 0;
        uint64_t h = 1469598103934665603ull;
        for (const uint32_t* scr : {f.top, f.bottom})
            for (int i = 0; i < 256 * 192; i++) h = (h ^ (scr[i] & 0xFFFFFF)) * 1099511628211ull;
        return h;
    }

    void state_test(const ntr::Frame& f) {
        if (!test.n) return;
        if (test.phase == 0 && frame == test.n) {
            if (!test.st) test.st = rt->new_state();
            const auto t0 = std::chrono::steady_clock::now();
            const bool restored = rt->save_state(*test.st);
            if (!restored) {
                test.save_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                test.phase = 1;
                test.hashes.clear();
                test.render_hashes.clear();
                std::fprintf(stderr, "state test: saved at frame %llu (%.2f ms, %u KB of melonDS state)\n",
                             (unsigned long long)frame, test.save_ms, rt->state_nds_len(*test.st) / 1024);
            } else {
                test.load_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - test.load_t0).count();
                frame = test.n;  // back in frame N
                test.phase = 2;
                test.mismatches = 0;
                test.render_mismatches = 0;
                test.first_bad = -1;
                std::fprintf(stderr, "state test: loaded, back at frame %llu (%.2f ms)\n", (unsigned long long)frame, test.load_ms);
            }
            return;
        }
        if (test.phase == 1 && frame > test.n) {
            test.hashes[frame] = f.state_hash;
            test.render_hashes[frame] = frame_fb_hash(f);
            if (frame == test.n + test.m) {
                test.load_t0 = std::chrono::steady_clock::now();
                rt->load_state(*test.st);
            }
        } else if (test.phase == 2 && frame > test.n) {
            const auto sh = test.hashes.find(frame);
            if (sh == test.hashes.end() || sh->second != f.state_hash) {
                test.mismatches++;
                if (test.first_bad < 0) test.first_bad = int(frame);
            }
            const auto rh = test.render_hashes.find(frame);
            if (rh == test.render_hashes.end() || rh->second != frame_fb_hash(f)) test.render_mismatches++;
            if (frame == test.n + test.m) {
                if (test.first_bad >= 0)
                    std::fprintf(stderr, "state test round %d: %llu frames replayed, %d differ, %d render differ, first at frame %d\n",
                                 test.round + 1, (unsigned long long)test.m, test.mismatches, test.render_mismatches, test.first_bad);
                else
                    std::fprintf(stderr, "state test round %d: %llu frames replayed, %d differ, %d render differ\n",
                                 test.round + 1, (unsigned long long)test.m, test.mismatches, test.render_mismatches);
                if (++test.round < test.rounds) {
                    test.n += test.m;
                    test.phase = 0;
                    state_test(f);  // save again right here
                } else {
                    test.n = 0;
                }
            }
        }
    }

    kq9e::net::RbInput live;  // the script's input now (rollback records it per frame)

    void refresh_input() {
        if (input_file.empty()) return;
        std::error_code ec;
        const auto sz = std::filesystem::file_size(input_file, ec);
        if (ec) return;  // missing: keep previous state
        const auto mt = std::filesystem::last_write_time(input_file, ec);
        if (ec) return;
        if (input_have_state && sz == input_size && mt == input_mtime) return;  // unchanged
        std::ifstream in(input_file);
        std::ostringstream ss;
        ss << in.rdbuf();
        Step parsed;
        if (parse_input_text(ss.str(), parsed)) {
            input_state = parsed;
            input_have_state = true;
            std::fprintf(stderr, "live input: re-read at frame %llu\n", (unsigned long long)frame);
        } else {
            std::fprintf(stderr, "live input: parse error in %s, keeping previous state\n", input_file.c_str());
        }
        input_size = sz;
        input_mtime = mt;
    }

    bool on_frame(const ntr::Frame& f) override {
        ++frame;
        live.pressed = 0;
        live.held = 0;
        live.tx = -1;
        live.ty = -1;
        const bool live_now = !input_file.empty() && (input_after == 0 || frame >= input_after);
        if (live_now) {
            if (input_after > 0 && !input_takeover_logged) {
                input_takeover_logged = true;
                std::fprintf(stderr, "live input: taking over at frame %llu\n", (unsigned long long)frame);
            }
            refresh_input();
            if (input_have_state && rt) {
                live.held = input_state.keys;
                live.pressed = input_state.keys;
                live.tx = input_state.touch ? input_state.tx : -1;
                live.ty = input_state.ty;
                if (!kq9e::net::rollback_rerunning()) {  // (re-running: the recorded input instead, see rollback_point)
                    rt->set_buttons(input_state.keys, input_state.keys);
                    if (input_state.touch) rt->touch(input_state.tx, input_state.ty);
                    else rt->release_touch();
                }
            } else if (rt && !kq9e::net::rollback_rerunning()) {
                rt->set_buttons(0, 0);
                rt->release_touch();
            }
        } else if (auto it = script.upper_bound(frame); it != script.begin() && rt) {
            // Script rows are changes. Record held buttons and touch on every step,
            // but only the row itself contributes a press to the input latch.
            --it;
            live.held = it->second.keys;
            live.pressed = it->first == frame ? it->second.keys : 0;
            live.tx = it->second.touch ? it->second.tx : -1;
            live.ty = it->second.ty;
            if (it->first == frame && !kq9e::net::rollback_rerunning()) {
                rt->set_buttons(it->second.keys, it->second.keys);
                if (it->second.touch) rt->touch(it->second.tx, it->second.ty);
                else rt->release_touch();
            }
        }
        state_test(f);
        if (shot_every && frame % shot_every == 0 && f.top && f.bottom) write_ppm(f);
        // Renderer checks (NTR_FRAME_HASHES=file): a hash of both screens per frame, to compare two renderers' runs.
        if (static FILE* hf = std::getenv("NTR_FRAME_HASHES") ? std::fopen(std::getenv("NTR_FRAME_HASHES"), "w") : nullptr;
            hf && f.top && f.bottom && !kq9e::net::rollback_rerunning()) {
            const uint64_t h = frame_fb_hash(f);
            std::fprintf(hf, "%llu %016llx\n", (unsigned long long)frame, (unsigned long long)h);
            std::fflush(hf);
        }
        // State hash dump (NTR_STATE_HASHES=file): one line per frame with Frame::state_hash (includes cpu.cycles).
        if (static FILE* sf = std::getenv("NTR_STATE_HASHES") ? std::fopen(std::getenv("NTR_STATE_HASHES"), "w") : nullptr;
            sf && !kq9e::net::rollback_rerunning()) {
            std::fprintf(sf, "%llu %016llx\n", (unsigned long long)frame, (unsigned long long)f.state_hash);
            std::fflush(sf);
        }
        if (frame % 300 == 0 && target_fps <= 0.0)
            std::fprintf(stderr, "frame %llu (%.2f ms emulation)\n", (unsigned long long)frame, f.emu_ms);
        // Online: held between frames while a player's data is missing, as the app does.
        // Testing: KQ9E_NET_GIVEUP_MS=n presses "Return to lobby" after holding n ms for an away player.
        static const long giveup = std::getenv("KQ9E_NET_GIVEUP_MS") ? std::atol(std::getenv("KQ9E_NET_GIVEUP_MS")) : -1;
        auto t0 = std::chrono::steady_clock::now();
        int last_sec = -1;
        while (kq9e::net::holding()) {
            kq9e::net::idle();
            const auto hi = kq9e::net::hold_info();
            const long ms = long(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
            if (ms / 1000 != last_sec && hi.kind != kq9e::net::HoldKind::Lag) {
                last_sec = int(ms / 1000);
                std::fprintf(stderr, "hold frame %llu: %s %s, %d s left\n", (unsigned long long)frame,
                             hi.kind == kq9e::net::HoldKind::Away ? "away" : "self-lost", hi.who.c_str(), hi.seconds_left);
            }
            if (giveup >= 0 && hi.kind != kq9e::net::HoldKind::Lag && ms >= giveup) {
                std::fprintf(stderr, "return to lobby at frame %llu\n", (unsigned long long)frame);
                kq9e::net::return_to_lobby();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        kq9e::net::net_note_outer_hold_us(
            uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count()));
        if (const std::string e = kq9e::net::last_event(); !e.empty()) std::fprintf(stderr, "event: %s\n", e.c_str());
        // Rollback: save the machine for this frame boundary, or go back (then this returns in an earlier frame).
        if (static const char* off = std::getenv("KQ9E_NET_DIRECT_OFF_FRAME"); off && frame == uint64_t(std::atoll(off))) {
            std::fprintf(stderr, "net: turning direct connections off at frame %llu (test)\n", (unsigned long long)frame);
            kq9e::net::set_direct(false);
        }
        if (rt) kq9e::net::rollback_point(live, frame);
        if (frame % 600 == 0 && kq9e::net::rollback_active())
            std::fprintf(stderr, "rollback: %s\n", kq9e::net::rollback_stats().c_str());
        if (target_fps > 0.0 && !kq9e::net::rollback_rerunning()) {
            const auto now = std::chrono::steady_clock::now();
            const double busy_ms =
                pace_init ? std::chrono::duration<double, std::milli>(now - frame_start_tp).count() : f.emu_ms;
            const auto period = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>(1.0 / target_fps));
            if (!pace_init) {
                pace_next = now + period;
                pace_init = true;
            } else {
                pace_next += period;
                if (now > pace_next + period) pace_next = now;
            }
            const auto margin = std::chrono::microseconds(1500);
            if (pace_next > now + margin) std::this_thread::sleep_until(pace_next - margin);
            while (std::chrono::steady_clock::now() < pace_next) {}
            const auto after = std::chrono::steady_clock::now();
            const double wall_ms = std::chrono::duration<double, std::milli>(after - frame_start_tp).count();
            frame_start_tp = after;
            if (frame % 300 == 0)
                std::fprintf(stderr, "frame %llu (%.2f ms emulation, %.2f ms busy, %.2f ms wall)\n",
                             (unsigned long long)frame, f.emu_ms, busy_ms, wall_ms);
        }
        return frame < frames;
    }
    std::vector<int16_t> audio;
    // headless emits audio during rollback replay, whereas the GUI suppresses it;
    // reference comparisons therefore run rollback off.
    std::vector<uint32_t> audio_buffer_counts;  // one stereo-frame count per actual on_audio callback (only when requested)
    std::string audio_buffers_path;
    void on_audio(const int16_t* samples, size_t n) override {
        audio.insert(audio.end(), samples, samples + n * 2);
        if (!audio_buffers_path.empty()) audio_buffer_counts.push_back(static_cast<uint32_t>(n));
    }
    bool write_audio_buffers(const std::string& path) const {
        if (path.empty()) return true;
        FILE* fp = std::fopen(path.c_str(), "wb");
        if (!fp) { std::fprintf(stderr, "cannot open %s for writing\n", path.c_str()); return false; }
        bool ok = true;
        for (uint32_t c : audio_buffer_counts) {
            const unsigned char b[4] = { (unsigned char)(c & 0xFF), (unsigned char)((c >> 8) & 0xFF),
                                         (unsigned char)((c >> 16) & 0xFF), (unsigned char)((c >> 24) & 0xFF) };
            if (std::fwrite(b, 1, 4, fp) != 4) { ok = false; break; }
        }
        if (std::fclose(fp) != 0) ok = false;
        if (!ok) std::fprintf(stderr, "error writing %s\n", path.c_str());
        return ok;
    }
    bool write_wav(const std::string& path) const {
        if (audio.size() > (0xFFFFFFFFu - 36u) / sizeof(int16_t)) {
            std::fprintf(stderr, "audio too large for WAV RIFF size\n");
            return false;
        }
        FILE* fp = std::fopen(path.c_str(), "wb");
        if (!fp) { std::fprintf(stderr, "cannot open %s for writing\n", path.c_str()); return false; }
        bool ok = true;
        auto u32 = [&](uint32_t v) { if (std::fwrite(&v, 4, 1, fp) != 1) ok = false; };
        auto u16 = [&](uint16_t v) { if (std::fwrite(&v, 2, 1, fp) != 1) ok = false; };
        const uint32_t bytes = uint32_t(audio.size() * 2);
        if (std::fwrite("RIFF", 1, 4, fp) != 4) ok = false;
        u32(36 + bytes);
        if (std::fwrite("WAVEfmt ", 1, 8, fp) != 8) ok = false;
        u32(16); u16(1); u16(2); u32(48000); u32(48000 * 4); u16(4); u16(16);
        if (std::fwrite("data", 1, 4, fp) != 4) ok = false;
        u32(bytes);
        if (ok && !audio.empty() && std::fwrite(audio.data(), 2, audio.size(), fp) != audio.size()) ok = false;
        if (std::fclose(fp) != 0) ok = false;
        if (!ok) std::fprintf(stderr, "error writing %s\n", path.c_str());
        return ok;
    }
    bool on_save(const uint8_t* data, size_t size) override {
        if (save_path.empty()) return false;
        if (FILE* fp = std::fopen(save_path.c_str(), "wb")) {
            const bool written = std::fwrite(data, 1, size, fp) == size;
            const bool closed = std::fclose(fp) == 0;
            return written && closed;
        }
        return false;
    }
    void write_ppm(const ntr::Frame& f) {
        char name[64];
        std::snprintf(name, sizeof name, "/frame_%06llu.ppm", (unsigned long long)frame);
        FILE* fp = std::fopen((out + name).c_str(), "wb");
        if (!fp) return;
        std::fprintf(fp, "P6\n256 384\n255\n");
        for (const uint32_t* scr : {f.top, f.bottom})
            for (int i = 0; i < 256 * 192; i++) {
                const uint32_t p = scr[i];
                const unsigned char rgb[3] = {uint8_t(p >> 16), uint8_t(p >> 8), uint8_t(p)};
                std::fwrite(rgb, 1, 3, fp);
            }
        std::fclose(fp);
    }
};

}  // namespace

int main(int argc, char** argv) {
    std::string rom_path, module_path, script_path, input_file_path, wav_path, mods_dir;
    HeadlessHost host;
    ntr::RuntimeOptions options;
    options.music_volume = gain_env_percent("KQ9E_MUSIC_GAIN", 100);
    options.sfx_volume = gain_env_percent("KQ9E_SFX_GAIN", 100);
    options.low_health_volume = gain_env_percent("KQ9E_LOWHEALTH_GAIN", 100);
    if (const char* hp = std::getenv("KQ9E_POKE_HP"); hp && *hp) {
        char* end = nullptr;
        const long value = std::strtol(hp, &end, 10);
        if (end != hp && !*end) options.debug_low_hp_value = static_cast<int>(std::clamp(value, 0l, 255l));
    }
    options.ds_wifi_timer = std::getenv("NTR_DS_WIFI_TIMER") != nullptr;  // as the app (off); on for comparisons
    // As the app: the native 2D renderer (NTR_RENDERER=melonds: melonDS's software renderer, for comparisons).
    options.video.renderer = (std::getenv("NTR_RENDERER") && std::string(std::getenv("NTR_RENDERER")) == "melonds")
                                 ? ntr::Renderer::Software
                                 : ntr::Renderer::Native2D;
    if (const char* fps_env = std::getenv("KQ9E_HEADLESS_FPS"); fps_env && fps_env[0]) {
        host.target_fps = std::atof(fps_env);
    }
    for (int i = 1; i < argc; i++) {
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (!std::strcmp(argv[i], "--rom")) rom_path = next();
        else if (!std::strcmp(argv[i], "--module")) module_path = next();
        else if (!std::strcmp(argv[i], "--frames")) host.frames = std::strtoull(next(), nullptr, 10);
        else if (!std::strcmp(argv[i], "--fps")) host.target_fps = std::atof(next());
        else if (!std::strcmp(argv[i], "--shot-every")) host.shot_every = std::strtoull(next(), nullptr, 10);
        else if (!std::strcmp(argv[i], "--out")) host.out = next();
        else if (!std::strcmp(argv[i], "--script")) script_path = next();
        else if (!std::strcmp(argv[i], "--input-file")) input_file_path = next();
        else if (!std::strcmp(argv[i], "--input-after")) host.input_after = std::strtoull(next(), nullptr, 10);
        else if (!std::strcmp(argv[i], "--save")) host.save_path = next();
        // [MODS] Optional --mods-dir / --mods path for headless mod verification.
        else if (!std::strcmp(argv[i], "--mods-dir") || !std::strcmp(argv[i], "--mods")) mods_dir = next();
        else if (!std::strcmp(argv[i], "--wav")) wav_path = next();
        else if (!std::strcmp(argv[i], "--audio-buffers")) host.audio_buffers_path = next();
        else if (!std::strcmp(argv[i], "--trace-threads")) options.trace_threads = true;
        else if (!std::strcmp(argv[i], "--perf")) options.perf = true;
        else if (!std::strcmp(argv[i], "--trace-calls")) options.trace_calls = true;
        else if (!std::strcmp(argv[i], "--profile")) options.profile_path = next();
        else if (!std::strcmp(argv[i], "--dump-ram")) {  // --dump-ram FRAME PATH
            const uint64_t fr = std::strtoull(next(), nullptr, 10);
            options.ram_dumps.push_back({fr, next()});
        }
    }
    if (rom_path.empty() || module_path.empty()) {
        std::fprintf(stderr, "usage: kq9e-headless --rom game.nds --module libkq9e_game.so [--frames N] [--shot-every K] [--out DIR] [--script FILE] [--input-file PATH] [--input-after FRAME]\n");
        return 2;
    }
    std::ifstream f(rom_path, std::ios::binary);
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (rom.empty()) {
        std::fprintf(stderr, "cannot read %s\n", rom_path.c_str());
        return 1;
    }
    std::vector<uint8_t> plain_rom = rom;
    if (!arm9i_is_plain(plain_rom)) ntr::vnand::modcrypt_decrypt(plain_rom);
    options.expected_rom_sha1 = ntr::to_hex(ntr::sha1(plain_rom));
    uint8_t requested_language = 1;
    if (const char* language_env = std::getenv("KQ9E_LANGUAGE"); language_env && language_env[0]) {
        char* end = nullptr;
        const long parsed = std::strtol(language_env, &end, 10);
        if (end != language_env && *end == '\0' && parsed >= 0 && parsed <= 255)
            requested_language = uint8_t(parsed);
    }
    if (const kq9e::RomRegion* region = kq9e::find_rom_region(rom.data(), rom.size()))
        options.language = kq9e::resolve_language(*region, requested_language).id;
    // [MODS] Apply NitroFS mods before booting Runtime and expose the mod hash to netplay.
    {
        const std::filesystem::path cli_mods = mods_dir;
        kq9e::mods::ModSet mod_set = kq9e::mods::scan_mods(
            kq9e::mods::resolve_mods_dir(mods_dir.empty() ? nullptr : &cli_mods, {}));
        std::string mod_err;
        if (!kq9e::mods::apply_mods(rom, mod_set, &mod_err)) {
            std::fprintf(stderr, "mods error: %s\n", mod_err.c_str());
            return 1;
        }
        kq9e::net::set_game_region(rom.size() >= 0x10 ? reinterpret_cast<const char*>(rom.data() + 0x0C) : "");
        kq9e::net::set_mod_info(mod_set.hash, mod_set.summary);
    }
    if (!script_path.empty()) host.script = load_script(script_path);
    if (!input_file_path.empty()) {
        host.input_file = input_file_path;
        std::fprintf(stderr, "headless: live input active from %s\n", input_file_path.c_str());
    } else if (host.input_after > 0) {
        std::fprintf(stderr, "headless: warning: --input-after ignored (no --input-file)\n");
        host.input_after = 0;
    }
    if (const char* t = std::getenv("NTR_STATE_TEST")) {
        unsigned long long n = 0, m = 0;
        int r = 1;
        std::sscanf(t, "%llu,%llu,%d", &n, &m, &r);
        host.test.n = n;
        host.test.m = m;
        host.test.rounds = std::max(1, r);
        options.frame_hash = true;
    }
    if (const char* sh = std::getenv("NTR_STATE_HASHES"); sh && sh[0]) {
        options.frame_hash = true;
    }
    if (!host.save_path.empty()) {
        std::ifstream s(host.save_path, std::ios::binary);
        options.save_data.assign(std::istreambuf_iterator<char>(s), std::istreambuf_iterator<char>());
    }
    std::filesystem::create_directories(host.out);
    ntr::GameCode code;
    if (!kq9e::load_module(module_path, code, rom.size() >= 0x10 ? reinterpret_cast<const char*>(rom.data() + 0x0C) : "")) {
        std::fprintf(stderr, "cannot load the game module %s; run Setup again to rebuild it\n", module_path.c_str());
        return 1;
    }
    std::fprintf(stderr, "game module: %zu functions\n", code.function_count);
    if (host.target_fps > 0.0) std::fprintf(stderr, "headless: pacing at %.2f fps\n", host.target_fps);
    std::unique_ptr<ntr::Runtime> rt;
    try {
        rt = ntr::Runtime::create(std::move(rom), code, host, std::move(options));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "runtime rejected the game module; run Setup again to rebuild it: %s\n", e.what());
        return 1;
    }
    host.rt = rt.get();
    kq9e::net::rollback_attach(rt.get());
    // The GUI enables rollback from settings via kq9e::net::set_rollback(...); headless has no settings UI,
    // so read it from the KQ9E_NET_ROLLBACK env var ("0" disables, unset leaves it off = existing behaviour).
    if (const char* rb = std::getenv("KQ9E_NET_ROLLBACK"); rb && std::strcmp(rb, "0") != 0) {
        kq9e::net::set_rollback(true);
    }
    int rc = rt->run();
    bool writes_ok = true;
    if (!wav_path.empty() && !host.write_wav(wav_path)) writes_ok = false;
    if (!host.audio_buffers_path.empty() && !host.write_audio_buffers(host.audio_buffers_path)) writes_ok = false;
    if (!writes_ok && rc == 0) rc = 1;
    return rc;
}
