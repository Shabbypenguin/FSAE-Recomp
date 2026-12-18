// Runtime for recompiled NDS games: the recompiled ARM9 code runs natively and drives the melonDS core,
// which emulates the rest of the console (ARM7, video, sound, timers, DMA, cartridge, Wi-Fi).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ntr/recomp.h"

namespace ntr {

// Recompiled code tables (from the generated func_table.c).
struct GameCode {
    const NtrFuncEntry* functions = nullptr;
    size_t function_count = 0;
    const NtrOverlayInfo* overlays = nullptr;
    size_t overlay_count = 0;
    std::string rom_sha1;
    std::string config_id;
};

// Verifies that a loaded module's embedded ROM identity matches `expected_rom_sha1` (lowercase hex).
// Returns true on match; otherwise returns false and fills `out_error` with a player-facing message.
bool verify_module_identity(const GameCode& code, const std::string& expected_rom_sha1,
                            std::string* out_error = nullptr);

// DS buttons (KEYINPUT bit order, with X and Y following L).
enum Key : uint32_t {
    KeyA = 1u << 0, KeyB = 1u << 1, KeySelect = 1u << 2, KeyStart = 1u << 3,
    KeyRight = 1u << 4, KeyLeft = 1u << 5, KeyUp = 1u << 6, KeyDown = 1u << 7,
    KeyR = 1u << 8, KeyL = 1u << 9, KeyX = 1u << 10, KeyY = 1u << 11,
};

// How the DS video output is rendered.
enum class Renderer {
    Software,  // melonDS's software renderer: exact, native 256x192 only
    OpenGL,    // classic OpenGL renderer: 2D and 3D at `scale` x the native resolution (GL 3.2)
    Compute,   // compute-shader renderer: more accurate than OpenGL when upscaled, also at `scale` x (GL 4.3)
    Native2D,  // ntr's own 2D renderer (native2d.hpp): 2D-only games; falls back to Software for anything it lacks
};

const char* renderer_name(Renderer r);

// Filtering of the game's 3D textures (OpenGL renderer): the DS reads each texture with nearest sampling, so upscaled
// textures show their texels as blocks. Smooth blends the four texels around a point; Sharp keeps the texels crisp and
// blends only in a band one pixel wide between them.
enum class TextureSmoothing { Off, Smooth, Sharp };

struct VideoSettings {
    Renderer renderer = Renderer::Software;
    int scale = 1;                   // internal resolution multiplier for the GL renderers (1-16)
    bool better_polygons = false;    // OpenGL: split quads better (fewer seams in upscaled 3D)
    bool hires_coordinates = true;   // Compute: keep sub-pixel vertex positions when upscaling
    bool stable_textures = false;    // all renderers: cut quads whose texture coordinates no perspective transform fits
                                     // into a grid, so the texture stays on the surface (the DS bends it by the view)
    TextureSmoothing texture_smoothing = TextureSmoothing::Off;  // OpenGL: bilinear filtering of the game's textures
    bool threaded = true;            // Software: render 3D on a worker thread
    bool interpolate = false;        // 3D at 60 fps: blend the game's 30 Hz scenes (one frame of latency)
    bool display_rate = false;       // with interpolate and a GL renderer: blend for each displayed frame instead,
                                     // through render_between() (3D at the display's refresh rate)
    int wide_extra = 0;              // GL renderers: extra 3D pixels on each side of the 256-wide picture, at 1x (widescreen);
                                     // the game's projection must be widened to match (the game's aspect)
    bool hud_edges = false;          // OpenGL: the HUD's sprite clusters sit at the edges of the wide picture, not in the middle
    int hud_scale = 100;             // OpenGL: the HUD's size in percent
};

// One finished frame of both screens.
struct Frame {
    // Software renderer: the two 256x192 screens (0xAARRGGBB); null for the GL renderers.
    const uint32_t* top = nullptr;
    const uint32_t* bottom = nullptr;
    // GL renderers: a GL_TEXTURE_2D_ARRAY of (256 x 192) * scale texels (wider with widescreen), layer 0 the top screen,
    // layer 1 the bottom.
    unsigned gl_texture = 0;
    int scale = 1;
    // Widescreen: the array texture is (256 + 2 * wide_extra) * scale texels wide (0: 256 * scale). The top screen's
    // picture fills it; the bottom screen's 256 pixels are in the middle.
    int wide_extra = 0;
    // Measurements of the emulation up to this frame (testing, see docs/TESTING.md).
    double emu_ms = 0;               // host time spent emulating this frame (not the frontend's pacing or presenting)
    uint64_t interp_steps = 0;       // instructions the interpreter ran for the frames' functions this frame
    uint64_t state_hash = 0;         // RuntimeOptions::frame_hash: a hash of the emulated memory and the CPU's clock
};

// Callbacks into the frontend.
class Host {
public:
    virtual ~Host() = default;
    // Called once per emulated frame. Return false to quit.
    virtual bool on_frame(const Frame& frame) = 0;
    // Interleaved stereo samples at 48000 Hz produced during the last frame.
    virtual void on_audio(const int16_t* samples, size_t frames) {}
    // Persists public.sav bytes produced by the game. Return true once durably written so the runtime
    // can clear its dirty flag; return false to retain dirty state and retry later (throttled ~1 s).
    virtual bool on_save(const uint8_t* data, size_t size) {
        (void)data;
        (void)size;
        return true;
    }
    // The console's Wi-Fi settings changed (its three connections, 3 x 256 bytes of firmware): the game registered
    // with the Wi-Fi Connection. Give them back in RuntimeOptions::wifi_settings to keep its user ID and friend code.
    virtual void on_wifi_settings(const uint8_t* data, size_t size) {}
    // One diagnostic line from the runtime, without its trailing newline: which subsystem owns what,
    // a fallback it had to take, an interpreter entry with no recompiled code, and the reason for a
    // fatal error (prefixed "fatal: ", delivered before the process aborts). Everything here also
    // goes to stderr, which is enough for a console build; a windowed frontend has no stderr, so if
    // it keeps a log file it should write these to it -- that file is the only record a player can
    // send back. Called from the emulation thread and possibly from melonDS's own threads; the
    // runtime serialises the calls.
    virtual void on_log(const char* line) {}
};

struct RuntimeOptions {
    std::vector<uint8_t> save_data;  // initial cartridge save memory (may be empty)
    std::string expected_rom_sha1;   // if non-empty, Runtime::create rejects a mismatched GameCode::rom_sha1
    int music_volume = 100;          // host-only channel gain, 0..100
    int sfx_volume = 100;            // host-only channel gain, 0..100
    int low_health_volume = 100;     // host-only beep gain, also scaled by sfx_volume
    int debug_low_hp_value = -1;     // headless diagnostic only; negative disables the main-RAM poke
    bool trace_calls = false;
    bool trace_threads = false;
    bool perf = false;         // log emulation cost and interpreter use every 60 frames
    bool fps_probe = false;    // log how often the game makes a new 3D frame, display capture and 3D screen use
    bool gx_probe = false;     // log how well each 3D scene's GX command stream matches the previous one
    bool gx_check = false;     // replay each 3D scene's GX commands and check the polygon list comes out the same
    uint64_t gx_dump_at_frame = 0;  // write the first 3D scene swapped in at or after this frame to gx_scene.txt
    bool frame_hash = false;   // Frame::state_hash (a few hundred microseconds a frame)
    bool trace_files = false;  // log which ROM file each cartridge read hits (with the frame number)
    bool net_log = false;      // log the console's internet traffic: DNS lookups and answers, TCP connections
    // Speed-ups (set_fast_cart, set_cpu_speed) at start.
    bool fast_cart = true;
    int cpu_speed = 4;
    // The DS Wi-Fi chip's timer (melonDS::NtrDSWifiTimer). Games that never use the chip (their wireless play is
    // hooked at a higher level) turn it off: much less scheduling work. Set before boot.
    bool ds_wifi_timer = true;
    // Online play: the DNS server the console's Wi-Fi settings use, which sends the game's Nintendo Wi-Fi Connection
    // lookups to a revival server (0.0.0.0: the host's own DNS).
    std::array<uint8_t, 4> online_dns{};
    uint8_t language = 1;      // the firmware's language, which the game plays in: 0 Japanese, 1 English, 2 French, 3 German, 5 Spanish
    std::string console_name;  // the console's name (its firmware nickname, up to 10 characters, UTF-8; empty: melonDS's)
    std::vector<uint8_t> wifi_settings;  // from Host::on_wifi_settings in an earlier run (may be empty)
    // Builds with KQ9E_TRACE_ENTRY only: write each function's first/last frame and call count here on exit.
    std::string profile_path;
    uint64_t dump_at_frame = 0;  // print the CPU state and recent function entries at this frame (debugging)
    // Write the 4 MB main RAM to <path> after these frames (reverse engineering: diff two dumps to find a variable).
    std::vector<std::pair<uint64_t, std::string>> ram_dumps;
    // The GL renderers need a current OpenGL context (3.2 core, or 4.3 for Compute) with its functions loaded through
    // melonDS's glad (gladLoadGLLoader) on the thread that calls run(). Without one they fall back to Software.
    VideoSettings video;
    // Where ntr-fatal.log is written. Empty means the working directory, which for a windowed launch
    // can be somewhere unwritable; a frontend that keeps a log file should point this at the same
    // directory so a crash record exists wherever the program was started from.
    std::string diag_dir;
};

class Runtime {
public:
    virtual ~Runtime() = default;
    static std::unique_ptr<Runtime> create(std::vector<uint8_t> rom, const GameCode& code, Host& host,
                                           RuntimeOptions options = {});

    // Boots the game and runs until the host asks to quit. Returns a process exit code.
    virtual int run() = 0;

    // Input (thread-safe to call from Host::on_frame).
    // Key bits that are held, and those that went down since the last call even if already released (input events
    // see taps shorter than a frame).
    virtual void set_buttons(uint32_t held, uint32_t pressed) = 0;
    virtual void touch(int x, int y) = 0;
    virtual void release_touch() = 0;

    // Video settings. A change takes effect at the next frame boundary; video() reports what is in use (a GL
    // renderer that failed to start falls back to Software).
    virtual void set_video(const VideoSettings& settings) = 0;
    virtual VideoSettings video() const = 0;

    // Speed-ups against the game's stalls. When an attack lands, the game loads and sets up data for a frame or two
    // of ARM9 time, more than its 30 Hz tick leaves: the tick runs late and the picture hitches (on the DS as well).
    // Cartridge reads without the card's delays (most of that load time; the game waits on every word):
    virtual void set_fast_cart(bool on) = 0;
    // Rollback: frames that are being run again are not drawn (Renderer::Native2D only; the others always draw).
    virtual void set_skip_draw(bool skip) = 0;
    // The ARM9 at 1, 2 or 4 times the DS's 67 MHz (from the next frame). The game is paced by VBlank, so a faster
    // CPU only waits longer in between.
    virtual void set_cpu_speed(int multiplier) = 0;
    // Host-only audio controls; never enter the guest state or frame hash.
    virtual void set_audio_gains(int music, int sfx, int low_health) = 0;

    // With VideoSettings::display_rate, from Host::on_frame: a frame shown `x` (0 to 1) of an emulated frame after
    // the current one, its 3D blended between the game's last two scenes. Returns a GL texture laid out like
    // Frame::gl_texture (valid until the next call), or 0 when the current frame is the one to show.
    virtual unsigned render_between(double x) = 0;

    // Rollback (online play): the whole machine at a frame boundary, kept in memory and loaded back later. Only
    // from Host::on_frame. Not available everywhere (states_supported()).
    struct State;
    struct StateDeleter {
        void operator()(State* s) const;
    };
    using StatePtr = std::unique_ptr<State, StateDeleter>;
    virtual bool states_supported() const { return false; }
    virtual StatePtr new_state() { return nullptr; }
    // Like setjmp: returns false when it saved; returns true again, later, when load_state() put the machine back
    // to this point (on_frame continues from here, in the frame the state was saved in).
    virtual bool save_state(State&) { return false; }
    // Does not return: execution continues in the save_state() that made the state.
    virtual void load_state(const State&) {}
    // Size of the serialised melonDS machine blob inside a state, in bytes (0 if not applicable).
    virtual uint32_t state_nds_len(const State&) const { return 0; }
    // Read guest memory at DS console addresses (0x02000000..0x02FFFFFF main RAM, 0x0E000000..0x0E003FFF
    // DTCM pseudo-region used by RetroAchievements). Call only from Host::on_frame (emulation thread, not
    // during a rollback re-run). Returns the number of bytes read; 0 for an unmapped address.
    virtual uint32_t read_memory(uint32_t address, void* out, uint32_t len) {
        (void)address; (void)out; (void)len; return 0;
    }
    // Guest threads that end are kept this many frames (a state that old can still be loaded). 0: freed at once.
    virtual void set_state_window(int frames) { (void)frames; }
};

// (There was a last_fatal() here. It could never work: fatal() aborts the process, so nothing in it
// runs afterwards to read the message, and no caller ever existed. The reason now goes to
// Host::on_log before the abort, and to ntr-fatal.log in RuntimeOptions::diag_dir.)

}  // namespace ntr
