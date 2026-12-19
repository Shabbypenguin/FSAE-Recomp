// Four Swords Recomp: the game window.
//
// Everything the program creates lives next to the executable by default, or in the folder
// given by --data <dir> / RECOMPLAUNCHER_DATA:
//   game/kq9e_game.dll (.so/.dylib)  the recompiled game, made by setup from your ROM
//   game/rom.nds                     your ROM (the game's data files are read from it)
//   saves/kq9e.sav                   the save; saves/backups/ keeps the last 10 versions
//   settings.ini                     preferences (Preferences menu)
//   logs/log-<pid>.log               one log per run
//   mods/                            optional mod folders
// The program itself, fonts/ and toolchain/ stay in the program folder.
//
// Menus: File (save import/export/delete, restart, exit), Multiplayer (later), Preferences (video, audio, controls),
// Help. Hotkeys: F1 = Preferences, F2 = next screen layout, F3 / R3 = swap screens (rebindable), F11 or Alt+Enter = fullscreen, Esc = show the menu bar in
// fullscreen / close a window. Mouse on the bottom screen = touch.
#include <SDL3/SDL.h>
#ifndef __PROSPERO__
#include <SDL3/SDL_opengl.h>
#if defined(_WIN32)
#include <d3d11.h>
#include <dxgi.h>
#endif
#endif
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

#ifdef __PROSPERO__
#include <functional>
#include <pthread.h>
#include <csignal>
#include <exception>
#include <fcntl.h>
#include <signal.h>
#endif

#include "app_settings.hpp"
#include "ra.hpp"
#include "console_ui.hpp"
#include "console_ui_logic.hpp"
#include "kq9e_version.h"
#include "update_check.hpp"
#include "game_language.hpp"
#include "i18n.hpp"
#include "i18n_common.hpp"
#include "i18n_app.hpp"
#include "i18n_ra.hpp"
#include "log_redaction.hpp"
#include "log_retention.hpp"
#include "paths.hpp"
#include "relay_directory.hpp"
#include "res/icon_png.h"
#include "screen_filter.hpp"
#include "ui_theme.hpp"
#include "backends/imgui_impl_sdl3.h"
#include "backends/imgui_impl_sdlrenderer3.h"
#include "imgui.h"
#include "module_loader.hpp"
#include "rom_server.hpp"
// [MODS] Stage A mods/ folder loader and NitroFS patcher.
#include "mods.hpp"
#include "netplay/wm_net.hpp"
#include "online_ui.hpp"
#include "ui_shot.hpp"
#include "ntr/runtime.hpp"
#include "setup.hpp"
#include "stall_watchdog.hpp"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using kq9e::Settings;

namespace {
struct DebugRect { ImVec2 min, max; };
std::vector<std::pair<std::string, DebugRect>> g_debug_items;
DebugRect g_debug_content{};
bool g_debug_content_valid = false;

constexpr double kFrameSeconds = 560190.0 / 33513982.0;  // one DS frame (about 59.83 Hz)
constexpr const char* kTitle = "Four Swords Recomp";
constexpr int kBackupsKept = 10;
constexpr uintmax_t kMaxLogBytes = 2u * 1024u * 1024u;

void prune_logs(const fs::path& log_dir, const std::string& current_name) {
    std::vector<kq9e::logs::TimedLogFile> files;
    std::error_code ec;
    for (fs::directory_iterator it(log_dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code file_ec;
        if (!it->is_regular_file(file_ec) || file_ec) continue;
        const std::string name = kq9e::path_to_utf8(it->path().filename());
        if (!name.starts_with("log-") || !name.ends_with(".log")) continue;
        const fs::file_time_type modified = it->last_write_time(file_ec);
        if (!file_ec) files.push_back({name, modified});
    }
    for (const std::string& name : kq9e::logs::select_log_files_to_prune(files, current_name)) {
        std::error_code remove_ec;
        fs::remove(log_dir / kq9e::path_from_utf8(name), remove_ec);
    }
}

void cap_existing_fatal_log(const fs::path& log_dir) {
    const fs::path fatal_log = log_dir / "ntr-fatal.log";
    std::error_code ec;
    if (fs::symlink_status(fatal_log, ec).type() != fs::file_type::regular || ec) return;
    if (fs::file_size(fatal_log, ec) <= kMaxLogBytes || ec) return;
    std::ofstream truncate(fatal_log, std::ios::binary | std::ios::trunc);
}

void setup_output(bool error, const std::string& text) {
    const std::string safe_text = kq9e::redact_log_line(text);
#ifdef _WIN32
    HANDLE handle = GetStdHandle(error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    if (!handle || handle == INVALID_HANDLE_VALUE) {
        handle = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    if (handle && handle != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(handle, safe_text.data(), DWORD(safe_text.size()), &written, nullptr);
        WriteFile(handle, "\r\n", 2, &written, nullptr);
        return;
    }
#else
    std::fprintf(error ? stderr : stdout, "%s\n", safe_text.c_str());
#endif
}

std::vector<uint8_t> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

uint8_t preferred_ui_language() {
    int count = 0;
    SDL_Locale** locales = SDL_GetPreferredLocales(&count);
    uint8_t language = count > 0 && locales && locales[0] && locales[0]->language
        ? kq9e::language_id_for_locale(locales[0]->language) : 1;
    SDL_free(locales);
    return language;
}

bool write_file(const fs::path& p, const std::vector<uint8_t>& data, std::string* error = nullptr) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    if (ec) {
        if (error) *error = ec.message();
        return false;
    }
    fs::path tmp = p;
    tmp += ".tmp-" + std::to_string(SDL_GetTicksNS());
    {
        std::ofstream out(tmp, std::ios::binary);
        if (!out) {
            if (error) *error = "cannot open temporary save file";
            return false;
        }
        out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        out.flush();
        if (!out) {
            out.close();
            fs::remove(tmp, ec);
            if (error) *error = "cannot write temporary save file";
            return false;
        }
        out.close();
        if (!out) {
            fs::remove(tmp, ec);
            if (error) *error = "cannot close temporary save file";
            return false;
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        ec = std::error_code(int(GetLastError()), std::system_category());
#else
    fs::rename(tmp, p, ec);
#endif
    if (!ec) return true;
    const std::string failure = ec.message();
    std::error_code cleanup;
    fs::remove(tmp, cleanup);
    if (error) *error = failure;
    return false;
}

std::string timestamp() {
    const std::time_t t = std::time(nullptr);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y%m%d-%H%M%S", std::localtime(&t));
    return buf;
}

// Starts this program again (no arguments); the caller then exits. On other systems main execs itself instead.
#ifdef _WIN32
std::wstring quote_windows_argument(std::wstring_view arg) {
    std::wstring quoted = L"\"";
    size_t slashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++slashes;
        } else if (ch == L'"') {
            quoted.append(slashes * 2 + 1, L'\\');
            quoted.push_back(ch);
            slashes = 0;
        } else {
            quoted.append(slashes, L'\\');
            slashes = 0;
            quoted.push_back(ch);
        }
    }
    quoted.append(slashes * 2, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

bool relaunch(int argc, char** argv) {
    wchar_t exe[MAX_PATH * 4];
    if (!GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)))) return false;
    std::wstring cmd = quote_windows_argument(exe);
    for (int i = 1; i < argc; ++i) {
        cmd.push_back(L' ');
        cmd += quote_windows_argument(kq9e::path_from_utf8(argv[i]).native());
    }
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
#endif

// Result of an asynchronous SDL file dialog, picked up on the next frame.
struct DialogResult {
    std::mutex m;
    std::string path;
    uint64_t next_id = 0, active_id = 0;
    int kind = 0;
    bool ready = false, pending = false, shutting_down = false;
};

struct DialogRequest {
    std::weak_ptr<DialogResult> result;
    uint64_t id;
    int kind;
};

void* begin_dialog(const std::shared_ptr<DialogResult>& result, int kind) {
    std::lock_guard<std::mutex> lock(result->m);
    if (result->pending || result->shutting_down) return nullptr;
    result->active_id = ++result->next_id;
    result->kind = kind;
    result->ready = false;
    result->pending = true;
    return new DialogRequest{result, result->active_id, kind};
}

void SDLCALL dialog_done(void* ud, const char* const* list, int) {
    std::unique_ptr<DialogRequest> request(static_cast<DialogRequest*>(ud));
    if (const auto result = request->result.lock()) {
        std::lock_guard<std::mutex> lock(result->m);
        if (!result->shutting_down && result->pending && result->active_id == request->id) {
            result->path = (list && list[0]) ? list[0] : "";
            result->kind = request->kind;
            result->ready = true;
            result->pending = false;
        }
    }
}

bool game_language_combo(uint8_t& language, std::span<const kq9e::GameLanguage> options) {
    if (options.empty()) options = kq9e::kAllGameLanguages;
    std::vector<const char*> labels;
    labels.reserve(options.size());
    int selected = 0;
    for (size_t i = 0; i < options.size(); ++i) {
        labels.push_back(options[i].name);
        if (options[i].id == language) selected = int(i);
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.f);
    if (!ImGui::Combo(kq9e::tr("Language"), &selected, labels.data(), int(labels.size()))) return false;
    language = options[size_t(selected)].id;
    return true;
}

class App;
bool setup_screen(App& app, const fs::path& base, std::string reason, bool rebuild_now, fs::path initial_rom = {});

#ifdef __PROSPERO__
alignas(16) static char crash_alt_stack[65536];
char exit_marker_path[1024]{};
char stderr_log_path[1024]{};
void append_exit_marker(const char* text) {
    const int fd = open(exit_marker_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    size_t size = 0;
    while (text[size]) ++size;
    size_t written = 0;
    while (written < size) {
        const ssize_t n = write(fd, text + written, size - written);
        if (n <= 0) break;
        written += static_cast<size_t>(n);
    }
    close(fd);
}
void atexit_marker() { append_exit_marker("atexit\n"); }
struct MainExitMarker {
    ~MainExitMarker() { append_exit_marker("main return\n"); }
};

void* setup_worker_trampoline(void* opaque) {
    stack_t alternate_stack{};
    alternate_stack.ss_sp = crash_alt_stack;
    alternate_stack.ss_size = sizeof(crash_alt_stack);
    sigaltstack(&alternate_stack, nullptr);
    std::unique_ptr<std::function<void()>> task(static_cast<std::function<void()>*>(opaque));
    (*task)();
    return nullptr;
}

uintptr_t crash_reference = 0;
char crash_diagnostic_path[1024]{};
char previous_crash_path[1024]{};

char* append_text(char* out, const char* text) {
    while (*text) *out++ = *text++;
    return out;
}
char* append_decimal(char* out, unsigned value) {
    char digits[16];
    unsigned count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value && count < sizeof(digits));
    while (count) *out++ = digits[--count];
    return out;
}
char* append_hex(char* out, uintptr_t value) {
    static constexpr char digits[] = "0123456789abcdef";
    out = append_text(out, "0x");
    bool started = false;
    for (int shift = int(sizeof(value) * 8) - 4; shift >= 0; shift -= 4) {
        const unsigned nibble = static_cast<unsigned>((value >> shift) & 0xf);
        if (nibble || started || shift == 0) {
            *out++ = digits[nibble];
            started = true;
        }
    }
    return out;
}
void crash_signal_handler(int signal_number, siginfo_t* info, void* context) {
    char buffer[1024];
    char* out = buffer;
    auto read_u64 = [](const unsigned char* base_ptr, size_t offset) -> uint64_t {
        uint64_t v = 0;
        std::memcpy(&v, base_ptr + offset, sizeof(v));
        return v;
    };
    const unsigned char* raw = static_cast<const unsigned char*>(context);
    unsigned mc_off = 64;
    if (raw) {
        for (unsigned p = 0; p <= 256; p += 8) {
            const uint64_t len = read_u64(raw, p + 200);
            const uint64_t fp = read_u64(raw, p + 208);
            if (len == 0x480 && (fp == 0x10002 || fp == 0x10000 || fp == 0x10001)) {
                mc_off = p;
                break;
            }
        }
    }
    const uintptr_t rip = raw ? static_cast<uintptr_t>(read_u64(raw, mc_off + 160)) : 0;
    const uintptr_t rsp = raw ? static_cast<uintptr_t>(read_u64(raw, mc_off + 184)) : 0;
    const uintptr_t rbp = raw ? static_cast<uintptr_t>(read_u64(raw, mc_off + 72)) : 0;
    out = append_text(out, "signal=");
    out = append_decimal(out, static_cast<unsigned>(signal_number));
    out = append_text(out, " addr=");
    out = append_hex(out, reinterpret_cast<uintptr_t>(info ? info->si_addr : nullptr));
    out = append_text(out, " rip=");
    out = append_hex(out, rip);
    out = append_text(out, " rsp=");
    out = append_hex(out, rsp);
    out = append_text(out, " rbp=");
    out = append_hex(out, rbp);
    out = append_text(out, " ref=");
    out = append_hex(out, crash_reference);
    out = append_text(out, " stack=");
    const bool rsp_ok = rsp >= 0x10000 && rsp < 0x800000000000ULL && (rsp % 8) == 0;
    const auto* stack = reinterpret_cast<const volatile uintptr_t*>(rsp);
    for (unsigned i = 0; i < 32 && rsp_ok; ++i) {
        if (i) *out++ = ',';
        out = append_hex(out, stack[i]);
    }
    *out++ = '\n';
    rename(crash_diagnostic_path, previous_crash_path);
    const int fd = open(crash_diagnostic_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        const size_t size = static_cast<size_t>(out - buffer);
        size_t written = 0;
        while (written < size) {
            const ssize_t n = write(fd, buffer + written, size - written);
            if (n <= 0) break;
            written += static_cast<size_t>(n);
        }
        close(fd);
    }
}
void install_crash_diagnostics(const fs::path& base) {
    std::error_code ec;
    fs::create_directories(base / "logs", ec);
    const std::string path = kq9e::path_to_utf8(base / "logs" / "crash.txt");
    std::snprintf(crash_diagnostic_path, sizeof(crash_diagnostic_path), "%s", path.c_str());
    const std::string previous_path = kq9e::path_to_utf8(base / "logs" / "crash.prev");
    std::snprintf(previous_crash_path, sizeof(previous_crash_path), "%s", previous_path.c_str());
    crash_reference = reinterpret_cast<uintptr_t>(&setup_worker_trampoline);
    struct sigaction action{};
    action.sa_sigaction = crash_signal_handler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_SIGINFO | SA_RESETHAND | SA_ONSTACK;
    for (const int signal_number : {SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE})
        sigaction(signal_number, &action, nullptr);
}
void install_exit_marker(const fs::path& base) {
    const std::string path = kq9e::path_to_utf8(base / "logs" / "exit.txt");
    std::snprintf(exit_marker_path, sizeof(exit_marker_path), "%s", path.c_str());
    std::atexit(atexit_marker);
}
void redirect_stderr_to_file(const fs::path& base) {
    std::error_code ec;
    fs::create_directories(base / "logs", ec);
    const std::string path = kq9e::path_to_utf8(base / "logs" / "stderr.txt");
    std::snprintf(stderr_log_path, sizeof(stderr_log_path), "%s", path.c_str());
    const int fd = ::open(stderr_log_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    dup2(fd, STDOUT_FILENO);
    dup2(fd, STDERR_FILENO);
    close(fd);
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
}
#endif

#ifdef __PROSPERO__
constexpr const char* kConsoleOskRows[4] = {"1234567890","qwertyuiop","asdfghjkl-","zxcvbnm._"};
constexpr int kConsoleOskRowLens[5] = {10,10,10,9,4};
#endif

class App final : public ntr::Host {
public:
    // Paths
    fs::path base, data_dir, settings_path, save_path, backup_dir;
    // SDL
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* screens[2] = {};  // 256 x 192 each: top, bottom
    kq9e::ScreenFilters filters;   // (only with SDL's GPU renderer on Vulkan)
    SDL_AudioStream* audio = nullptr;
    std::vector<SDL_Gamepad*> pads;
    float ui_display_scale = 1.f;
    ntr::Runtime* rt = nullptr;
    Settings settings;
    const kq9e::RomRegion* game_region = nullptr;
    uint8_t boot_language = 1;

    // Input
    uint32_t held = 0, last_held = 0;
    bool touching = false;
    // PS5 touchpad as a trackpad: a finger moves a cursor over the bottom screen, pressing the pad touches there.
    int pad_finger = -1;
    float pad_x = 0.f, pad_y = 0.f;            // last finger position, normalised 0..1
    float cur_x = 128.f, cur_y = 96.f;         // cursor, bottom-screen pixels
    Uint64 cursor_until = 0;                   // show the cursor until this time (ns)
    SDL_FRect top_rect{}, bottom_rect{};
    Uint64 next_frame = 0;

    // UI state
    bool show_prefs = false, show_about = false, show_ra_achievements = false;
    std::vector<kq9e::ra::Achievement> ra_achievement_cache;
    bool ra_list_dirty = true;
    bool console_prefs_open = false;
    kq9e::console_ui::PrefScreenState console_prefs;
    kq9e::console_ui::PrefInput console_prefs_input;
    enum ConsolePrefsEdit { CPE_None = 0, CPE_PlayerName, CPE_RaUser, CPE_RaPass } console_prefs_edit = CPE_None;
    std::string console_prefs_edit_before;
    // [MODS] In-app Mods manager window state.
    bool show_mods = false, mods_restart_needed = false;
    fs::path mods_dir;
    kq9e::mods::ModSet mod_ui_set;
    kq9e::OnlineWindow online{settings, [this] { settings_changed(); }, [this](const std::string& m) { notify(m); }};
    enum PrefsTab { TabNone = -1, TabVideo, TabAudio, TabControls, TabGeneral };
    int open_tab = TabNone;       // select this Preferences tab on the next frame
    std::array<char, 17> netplay_name_buf{};
    std::string ra_signin_error;
    std::array<char, 64> ra_user_buf{};
    std::array<char, 64> ra_pass_buf{};
    std::string netplay_name_loaded_value;
    bool netplay_name_loaded = false;
    bool menu_forced = false;     // Esc in fullscreen
    float menu_height_px = 0;     // in render pixels, 0 when hidden
    int capture_key = -1, capture_pad = -1;  // Controls page: waiting for a key / pad input for this button
    bool console_controls_pad = false;       // Controls tab: show gamepad bindings instead of keyboard
    kq9e::console_ui::CaptureCancelHold console_cancel_hold;
    kq9e::PadInput console_cancel_candidate{};
    enum class Confirm { None, Import, Delete, Restart } confirm = Confirm::None;
    fs::path import_path;
    std::string message;
    Uint64 message_until = 0;
    bool message_toast_drawn = false;
    ImVec2 message_toast_pos{}, message_toast_size{};
    bool game_hint_drawn = false;
    ImVec2 game_hint_pos{}, game_hint_size{};
    std::atomic<bool> save_write_failed{false};
    std::shared_ptr<DialogResult> dialog = std::make_shared<DialogResult>();
    enum { DlgImport = 1, DlgExport = 2 };
    bool quit = false, restart = false;
    bool game_started = false;
    Uint64 game_hint_until = 0;
    bool console_home = false;
    bool gameplay_entry_logged = false;
    bool desktop_gameplay_entry_logged = false;
    Uint64 last_console_source_log = 0;
    kq9e::console_ui::InputSource last_logged_console_source = kq9e::console_ui::InputSource::Keyboard;
    std::unordered_set<SDL_JoystickID> first_pad_input_logged;
    bool first_key_logged = false, first_mouse_logged = false;
    std::atomic<uint64_t> emulated_frames{0};
    std::atomic<uint64_t> last_frame_ms{0}, last_ui_ms{0};
    std::atomic<bool> in_gameplay{false}, window_minimized{false};
    bool console_online = false;
    int console_room_selection = 0;
    kq9e::console_ui::OnlineDialogState console_online_dialog;
    bool console_text_input = false;
#ifdef __PROSPERO__
    bool console_osk_open = false;
    int console_osk_row = 0;
    int console_osk_col = 0;
    bool console_osk_shift = false;
#endif
    int console_selection = 0;
    uint32_t console_last_keys = 0;
    kq9e::console_ui::InputSource console_input_source=kq9e::console_ui::InputSource::Keyboard;
    kq9e::console_ui::ControllerFamily console_controller_family=kq9e::console_ui::ControllerFamily::Generic;
    float console_quit_progress = 0.f;
    bool console_flip_screen = false, swallow_start_select = false, suppress_game_input_frame = false;
    kq9e::console_ui::ChordState console_chords;
    kq9e::UpdateChecker update_checker;
    kq9e::UpdateResult update_result;
    bool update_result_logged = false;
    // The project's public relay list: cache on disk, one background fetch per run.
    kq9e::RelayDirectory relay_directory;
    uint64_t applied_relay_generation = 0;
    bool relay_error_logged = false;

    bool init() {
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) return fail("SDL_Init failed");
        const bool console_ui = settings.console_ui;
        const int win_w = settings.window_w > 0 ? settings.window_w : (console_ui ? 1280 : 512);
        const int win_h = settings.window_h > 0 ? settings.window_h : (console_ui ? 720 : 768 + 22);
        window = SDL_CreateWindow(kTitle, win_w, win_h, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!window) return fail("cannot open the game window");
        const char* rl = std::getenv("RECOMPLAUNCHER");
        if (rl && std::strcmp(rl, "1") == 0) {
            log("update check skipped: launched by RecompLauncher");
        } else {
            update_checker.start(KQ9E_VERSION_STRING);
        }
        SDL_SetWindowMinimumSize(window, 256, 192 + 22);
        clamp_window_to_display();
        // Application icon (embedded PNG from kq9e/res/icon_png.h, decoded at startup).
        if (SDL_IOStream* io = SDL_IOFromConstMem(kIconPng, (int)kIconPngSize)) {
            if (SDL_Surface* icon = SDL_LoadPNG_IO(io, true)) {
                SDL_SetWindowIcon(window, icon);
                SDL_DestroySurface(icon);
            }
        }
        // Renderer selection is a startup setting; the PS5 shim owns this choice.
        const char* want = std::getenv("NTR_SDL_RENDERER");
        std::string renderer_requested = settings.renderer;
        bool gpu_low_power = settings.gpu_low_power;
#ifdef __PROSPERO__
        renderer_requested = "auto";
        gpu_low_power = false;
#endif
        if (!(want && std::string(want) == "default")) {
            const auto create_auto = [&] {
                SDL_SetHint(SDL_HINT_RENDER_GPU_LOW_POWER, gpu_low_power ? "1" : "0");
                SDL_SetHint(SDL_HINT_GPU_DRIVER, "vulkan");
                renderer = SDL_CreateRenderer(window, "gpu");
                if (renderer && !filters.init(renderer)) {
                    SDL_DestroyRenderer(renderer);
                    renderer = nullptr;
                }
                if (!renderer) {
                    SDL_ResetHint(SDL_HINT_GPU_DRIVER);
                    renderer = SDL_CreateRenderer(window, nullptr);
                }
            };
            if (renderer_requested == "auto") create_auto();
            else if (renderer_requested == "vulkan" || renderer_requested == "direct3d12") {
                SDL_SetHint(SDL_HINT_RENDER_GPU_LOW_POWER, gpu_low_power ? "1" : "0");
                SDL_SetHint(SDL_HINT_GPU_DRIVER, renderer_requested.c_str());
                renderer = SDL_CreateRenderer(window, "gpu");
                if (renderer && !filters.init(renderer))
                    log("renderer: filters unavailable for selected GPU backend");
            } else {
                renderer = SDL_CreateRenderer(window, renderer_requested.c_str());
            }
            if (!renderer) {
                log("renderer: selected '" + renderer_requested + "' failed; falling back to auto/default");
                notify(kq9e::tr("The selected renderer could not start; using the default."));
                create_auto();
            }
        }
        if (!renderer) renderer = SDL_CreateRenderer(window, nullptr);
        if (!renderer) return fail("renderer could not start");
        if (!filters.available() && !filters.init(renderer))
            SDL_Log("screen filters unavailable (no Vulkan): %s", SDL_GetError());
        SDL_Log("renderer: %s", SDL_GetRendererName(renderer));
#ifdef __PROSPERO__
        log("renderer: " + std::string(SDL_GetRendererName(renderer)));
#else
        log("renderer: requested=" + renderer_requested + " actual=" + SDL_GetRendererName(renderer) +
            " low_power=" + std::string(gpu_low_power ? "on" : "off") +
            " filters=" + (filters.available() ? "available" : "unavailable"));
        SDL_PropertiesID renderer_props = SDL_GetRendererProperties(renderer);
        auto* gpu = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(
            renderer_props, SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
        if (gpu) {
            SDL_PropertiesID gpu_props = SDL_GetGPUDeviceProperties(gpu);
            const char* gpu_name = SDL_GetStringProperty(gpu_props, SDL_PROP_GPU_DEVICE_NAME_STRING, "unknown");
            const char* gpu_driver = SDL_GetGPUDeviceDriver(gpu);
            log("renderer gpu: driver=" + std::string(gpu_driver && *gpu_driver ? gpu_driver : "unknown") +
                " adapter=" + std::string(gpu_name && *gpu_name ? gpu_name : "unknown"));
        } else if (std::string(SDL_GetRendererName(renderer)) == "gpu")
            log("renderer gpu: adapter unavailable through SDL renderer properties");
#ifdef _WIN32
        if (std::string(SDL_GetRendererName(renderer)) == "direct3d11") {
            auto* device = static_cast<ID3D11Device*>(SDL_GetPointerProperty(
                renderer_props, SDL_PROP_RENDERER_D3D11_DEVICE_POINTER, nullptr));
            IDXGIDevice* dxgi_device = nullptr;
            IDXGIAdapter* adapter = nullptr;
            DXGI_ADAPTER_DESC desc{};
            if (device && SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi_device))) &&
                SUCCEEDED(dxgi_device->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&desc))) {
                char name[256]{};
                if (WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr))
                    log("renderer d3d11: adapter=" + std::string(name) + " vendor=" + std::to_string(desc.VendorId));
                else log("renderer d3d11: adapter unavailable");
            } else log("renderer d3d11: adapter unavailable");
            if (adapter) adapter->Release();
            if (dxgi_device) dxgi_device->Release();
        }
#endif
        if (std::string(SDL_GetRendererName(renderer)) == "opengl") {
            using GLGetStringFn = const unsigned char* (GLAPIENTRY*)(unsigned int);
            auto gl_get_string = reinterpret_cast<GLGetStringFn>(SDL_GL_GetProcAddress("glGetString"));
            if (SDL_GL_GetCurrentContext() && gl_get_string) {
                const auto* adapter = gl_get_string(0x1F01); // GL_RENDERER
                const char* adapter_name = adapter ? reinterpret_cast<const char*>(adapter) : nullptr;
                log("renderer opengl: adapter=" + std::string(adapter_name && *adapter_name ? adapter_name : "unknown"));
            } else log("renderer opengl: adapter unavailable (no current GL context)");
        }
        int display_w = 0, display_h = 0;
        SDL_GetWindowSize(window, &display_w, &display_h);
        log("display: " + std::to_string(display_w) + "x" + std::to_string(display_h) +
            " scale=" + std::to_string(SDL_GetWindowDisplayScale(window)) +
            " fullscreen=" + (settings.fullscreen ? "yes" : "no"));
#endif
        SDL_SetRenderVSync(renderer, 0);
        for (SDL_Texture*& t : screens) {
            t = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 256, 192);
            if (!t) {
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kTitle, "The game screens could not be created.", window);
                for (SDL_Texture*& created : screens) {
                    if (created) SDL_DestroyTexture(created);
                    created = nullptr;
                }
                if (audio) SDL_DestroyAudioStream(audio), audio = nullptr;
                filters.shutdown();
                SDL_DestroyRenderer(renderer);
                renderer = nullptr;
                return false;
            }
        }
        SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 48000};
        audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (audio) SDL_ResumeAudioStreamDevice(audio);

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;  // window positions are not worth a file
        // Keyboard navigation only: ImGui's gamepad nav uses the face buttons (Square opens the menu bar),
        // which clashes with the game's controls. Menus are used with the mouse or keyboard.
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        float scale = SDL_GetWindowDisplayScale(window);
        if (!(scale > 0.5f)) scale = 1.f;
        if (const char* se = std::getenv("KQ9E_UI_SCALE")) {
            try { float s = std::stof(se); if (s == 1.f || s == 2.f || s == 3.f) scale = s; } catch (...) {}
        }
        ui_display_scale = scale;
        ImGui::StyleColorsDark();
        kq9e::apply_theme();
        ImGui::GetStyle().ScaleAllSizes(scale);
        kq9e::init_fonts(scale, base);
        io.FontGlobalScale = (1.f / kq9e::font_supersample()) / std::max(1.f, SDL_GetWindowPixelDensity(window));
        ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
        ImGui_ImplSDLRenderer3_Init(renderer);
        // The project's relay list, before anything draws: the cache (or the built-in entry) is read
        // synchronously and merged into the saved relays; the network fetch runs in the background.
        relay_directory.init(data_dir / "relays.json", kq9e::net::kProtocol);
        {
            const auto relays = relay_directory.poll();
            applied_relay_generation = relays.generation;
            if (kq9e::merge_official_relays(settings, relays.official) &&
                !kq9e::save_settings(settings_path, settings))
                log("relays: could not save settings.ini");
            log("relays: " + std::to_string(relays.official.size()) + " official from " + relays.source);
        }
        // Screenshots must not depend on the network.
        if (!std::getenv("KQ9E_UI_SHOT")) relay_directory.start_remote();
        next_frame = SDL_GetTicksNS();
        return true;
    }


    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(dialog->m);
            dialog->shutting_down = true;
            dialog->pending = false;
            dialog->ready = false;
            ++dialog->active_id;
        }
        filters.shutdown();
        ImGui_ImplSDLRenderer3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        SDL_Quit();
    }

    void run_ui_shot(const std::string& scene, const std::string& out_path) {
        if (const char* forced = std::getenv("KQ9E_UI_UPDATE_TAG"); forced && *forced) {
            update_result.state = kq9e::UpdateState::Available;
            update_result.latest_tag = forced;
            update_result.html_url = "https://github.com/Shabbypenguin/FSAE-Recomp/releases";
        } else {
            update_result = {};
        }
        if (const char* code = std::getenv("KQ9E_UI_REGION"))
            game_region = kq9e::region_for_game_code(code);
        int ui_scale = 1;
        if (const char* se = std::getenv("KQ9E_UI_SCALE")) {
            try { float s = std::stof(se); if (s == 1.f || s == 2.f || s == 3.f) ui_scale = int(s); } catch (...) {}
        }
        const bool is_setup = (scene.rfind("setup-", 0) == 0);
        const bool is_game_hint_scene = scene == "game-swap-hint" || scene == "game-swap-hint-toast";
        const bool is_console_setup = (scene.rfind("setup-console-", 0) == 0);
        const bool is_console_scene = scene.rfind("console-home-", 0) == 0 ||
            scene.rfind("console-online-", 0) == 0 || scene.rfind("console-prefs-", 0) == 0 ||
            is_console_setup;
        const bool is_filter_scene = (scene.rfind("filter-", 0) == 0);
        float filter_dst_scale = 2.f;
        bool custom_filter_scale = false;
        if (const char* se = std::getenv("KQ9E_UI_FILTER_SCALE")) {
            try {
                const float s = std::stof(se);
                if (std::isfinite(s) && s >= 1.f && s <= 6.f) {
                    filter_dst_scale = s;
                    custom_filter_scale = true;
                }
            } catch (...) {}
        }
        // Setup panel natural height at scale 1 is ~680 px (see report); capture tall enough to hold it.
        const bool narrow = (scene.find("-narrow") != std::string::npos);
        const int base_w = is_console_scene ? 1280 : (narrow ? 512 : 1120);
        int base_h = is_setup ? (is_console_setup ? 720 : 620) : (narrow ? 790 : (scene == "prefs-controls-short" ? 560 : 800));
        int w = base_w * ui_scale;
        int h = base_h * ui_scale;
        if (const char* viewport = std::getenv("KQ9E_UI_VIEWPORT")) {
            int vw = 0, vh = 0;
            if (std::sscanf(viewport, "%dx%d", &vw, &vh) == 2 && vw > 0 && vh > 0) {
                w = vw;
                h = vh;
            }
        }
        if (is_filter_scene && custom_filter_scale) {
            w = int(std::ceil(256.f * filter_dst_scale)) + 32;
            h = int(std::ceil(192.f * filter_dst_scale)) + 32;
        }
        SDL_SetWindowSize(window, w, h);
        // A scene names the interface it captures: `console-*` scenes capture the console UI, every
        // other scene the windowed desktop UI. Set here rather than inherited from the build default
        // (which is console UI on), so both sets of shots are reproducible from any build.
        settings.console_ui = is_console_scene;
        console_home = is_console_scene;
        if (is_setup) {
            setup_screen(*this, base, "", false);
            kq9e::ui_shot::write_png(renderer, out_path);
            return;
        }
        if (is_game_hint_scene) {
            settings.layout = kq9e::Layout::Single;
            game_started = true;
            game_hint_until = SDL_GetTicksNS() + 5'000'000'000ull;
            if (scene == "game-swap-hint-toast") notify("Test notification");
        }
        if (is_console_scene) {
            settings.console_ui = true;
            console_home = scene.rfind("console-online-",0) != 0;
            console_online = scene.rfind("console-online-",0) == 0;
            console_prefs_open = scene.rfind("console-prefs-",0) == 0;
            if (console_prefs_open) {
                console_home = false;
                console_prefs.tab = scene == "console-prefs-audio" ?
                    int(kq9e::console_ui::PrefTab::Audio) :
                    scene == "console-prefs-video" ? int(kq9e::console_ui::PrefTab::Video) :
                    scene == "console-prefs-controls" ? int(kq9e::console_ui::PrefTab::Controls) :
                    int(kq9e::console_ui::PrefTab::General);
                console_prefs.selection = console_prefs.tab == int(kq9e::console_ui::PrefTab::Audio) ? 1 :
                    console_prefs.tab == int(kq9e::console_ui::PrefTab::Video) ? 3 :
                    console_prefs.tab == int(kq9e::console_ui::PrefTab::Controls) ? 15 : 3;
                console_prefs.scroll = 0;
            }
            console_room_selection = 0;
            settings.layout = kq9e::Layout::Single;
            if (scene == "console-home-online") console_selection = 1;
            else if (scene == "console-home-preferences") console_selection = 2;
            else if (scene == "console-home-quit" || scene == "console-home-quit-holding") console_selection = 3;
            else console_selection = 0;
            if (scene == "console-home-quit-holding") console_quit_progress = .55f;
            if(scene=="console-online-relays-dialog") console_online_dialog.dialog=kq9e::console_ui::OnlineDialog::Relays;
            else if(scene=="console-online-delete-relay-confirm") {
                console_online_dialog.dialog=kq9e::console_ui::OnlineDialog::DeleteRelay;
                console_online_dialog.selection=1;
            }
            else if(scene=="console-online-create-room"||scene=="console-online-create-room-error")
                console_online_dialog.dialog=kq9e::console_ui::OnlineDialog::CreateRoom;
            else if(scene=="console-online-password-dialog"||scene=="console-online-password-error")
                console_online_dialog.dialog=kq9e::console_ui::OnlineDialog::Password;
            if(console_online_dialog.dialog!=kq9e::console_ui::OnlineDialog::None) {
                if(console_online_dialog.dialog!=kq9e::console_ui::OnlineDialog::DeleteRelay)
                    console_online_dialog.selection=0;
                if(console_online_dialog.dialog==kq9e::console_ui::OnlineDialog::CreateRoom) {
                    std::snprintf(console_online_dialog.room_name.data(),console_online_dialog.room_name.size(),"Chambers Run");
                    std::snprintf(console_online_dialog.password.data(),console_online_dialog.password.size(),"");
                    if(std::string(scene)=="console-online-create-room-error")
                        console_online_dialog.error="No response from relay.";
                } else if(console_online_dialog.dialog==kq9e::console_ui::OnlineDialog::Password) {
                    std::snprintf(console_online_dialog.password.data(),console_online_dialog.password.size(),"");
                    if(std::string(scene)=="console-online-password-error")
                        console_online_dialog.error="No response from relay.";
                }
            }
        } else if (scene == "about") {
            show_about = true;
        } else if (scene == "update-notice") {
            // Capture the application menu bar itself at both narrow and full window sizes.
        } else if (scene.rfind("prefs-", 0) == 0) {
            show_prefs = true;
            std::string tab = scene.substr(6);
            if (tab.size() > 7 && tab.compare(tab.size() - 7, 7, "-narrow") == 0) tab.erase(tab.size() - 7);
            if (tab == "video") {
                open_tab = TabVideo;
                settings.layout = kq9e::Layout::Stacked;
                settings.screen_gap = 16;
                settings.integer_scale = true;
                settings.filter = int(kq9e::ScreenFilter::LcdGrid);
                settings.filter_strength = 85;
            } else if (tab == "audio") open_tab = TabAudio;
            else if (tab.rfind("controls", 0) == 0) open_tab = TabControls;
            else if (tab == "general") open_tab = TabGeneral;
        } else if (scene.rfind("online-", 0) == 0) {
            online.open = true;
        } else if (scene.rfind("filter-", 0) == 0) {
            int fidx = 0;
            if (scene == "filter-sharp") fidx = 1;
            else if (scene == "filter-smooth") fidx = 2;
            else if (scene == "filter-crt") fidx = 3;
            else if (scene == "filter-scanlines") fidx = 4;
            else if (scene == "filter-lcdgrid") fidx = 5;
            else if (scene == "filter-handheld") fidx = 6;
            else if (scene == "filter-lcdhandheld") fidx = 7;
            else if (scene == "filter-crtplus") fidx = 8;
            else if (scene == "filter-edgesmoothing") fidx = 9;
            else if (scene == "filter-dscolour") fidx = 10;
            settings.filter = fidx;
            settings.filter_strength = 85;
            if (const char* se = std::getenv("KQ9E_UI_FILTER_STRENGTH")) {
                try {
                    const int value = std::stoi(se);
                    if (value >= 0 && value <= 100) settings.filter_strength = value;
                } catch (...) {}
            }
            settings.smooth = false;
            const char* pattern_env = std::getenv("KQ9E_UI_FILTER_PATTERN");
            const bool flat_pattern = pattern_env && std::string(pattern_env) == "flat";
            const bool gradient_x = pattern_env && std::string(pattern_env) == "gradient-x";
            void* px; int pitch;
            if (SDL_LockTexture(screens[0], nullptr, &px, &pitch)) {
                for (int y = 0; y < 192; y++)
                    for (int x = 0; x < 256; x++) {
                        const uint8_t gradient = uint8_t(16 + x * 224 / 255);
                        uint8_t r = flat_pattern ? 0xB0 : (gradient_x ? gradient : (uint8_t)(x));
                        uint8_t g = flat_pattern ? 0xB0 : (gradient_x ? gradient : (uint8_t)(y));
                        uint8_t b = flat_pattern ? 0xB0 : (gradient_x ? gradient : (uint8_t)((x + y) & 0xFF));
                        if (!flat_pattern && !gradient_x) {
                            if (x > 60 && x < 120 && y > 40 && y < 100) { r = 0x38; g = 0xA8; b = 0x56; }
                            if (x > 140 && x < 200 && y > 80 && y < 140) { r = 0xCF; g = 0x44; b = 0x3C; }
                            if (x > 30 && x < 90 && y > 120 && y < 180) { r = 0x3C; g = 0x78; b = 0xD0; }
                            if ((x % 8 == 0) || (y % 8 == 0)) { r = (uint8_t)(r * 0.7); g = (uint8_t)(g * 0.7); b = (uint8_t)(b * 0.7); }
                        }
                        uint32_t* row = (uint32_t*)((uint8_t*)px + y * pitch);
                        row[x] = (0xFFu << 24) | (b << 16) | (g << 8) | r;
                    }
                SDL_UnlockTexture(screens[0]);
            }
            for (int i = 0; i < 5; i++) {
                int w, h; SDL_GetRenderOutputSize(renderer, &w, &h);
                const float sc = custom_filter_scale ? filter_dst_scale : float(ui_scale) * 2.f;
                const float dw = 256.f * sc;
                const float dh = 192.f * sc;
                SDL_FRect dst{(w - dw) * 0.5f, (h - dh) * 0.5f, dw, dh};
                SDL_SetRenderViewport(renderer, nullptr);
                SDL_SetRenderClipRect(renderer, nullptr);
                SDL_SetRenderDrawColor(renderer, 0x11, 0x16, 0x1F, 255);
                SDL_RenderClear(renderer);
                kq9e::ScreenFilter f = kq9e::ScreenFilter(settings.filter);
                SDL_SetTextureScaleMode(screens[0], settings.smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
                bool on = filters.available() && filters.begin(f, 0, screens[0], dw, dh, settings.filter_strength / 100.f);
                SDL_RenderTexture(renderer, screens[0], nullptr, &dst);
                if (on) filters.end();
                SDL_RenderPresent(renderer);
                SDL_Delay(16);
            }
kq9e::ui_shot::write_png(renderer, out_path);
            return;
        }
        auto draw_frame = [&]() {
            if (settings.console_ui && console_prefs_open) {
                draw_console_prefs_page();
#ifdef __PROSPERO__
                if (console_osk_open &&  (console_prefs_edit != CPE_None) ) draw_console_osk();
#endif
                if (std::getenv("KQ9E_UI_SHOT")) {
                    const auto stats = kq9e::console_ui::last_layout_stats();
                    std::ofstream log(std::string(std::getenv("KQ9E_UI_SHOT")) + ".layout.txt");
                    log << "scene=" << scene << "\nOVERLAP_COUNT=" << stats.overlaps
                        << "\ntext_outside_content=" << stats.text_outside
                        << "\noutside_safe=" << stats.outside_safe << "\n";
                }
            } else if (console_online && settings.console_ui) {
                draw_console_online_page();
            } else if (console_home && settings.console_ui) {
                set_console_hint_mode();
                const std::string notice = update_result.state == kq9e::UpdateState::Available
                    ? "Update available: " + update_result.latest_tag : "";
                (void)kq9e::console_ui::draw(console_selection, console_quit_progress, notice,
                                             update_result.html_url);
                if (std::getenv("KQ9E_UI_SHOT")) {
                    const auto stats = kq9e::console_ui::last_layout_stats();
                    std::ofstream log(std::string(std::getenv("KQ9E_UI_SHOT")) + ".layout.txt");
                    log << "scene=" << scene << "\nOVERLAP_COUNT=" << stats.overlaps
                        << "\ntext_outside_content=" << stats.text_outside
                         << "\noutside_safe=" << stats.outside_safe << "\n";
                }
            } else {
                draw_menu_bar();
            }
            if (show_prefs) draw_prefs();
            if (show_about) draw_help();
            if (std::getenv("KQ9E_UI_SHOT") && (show_prefs || show_about)) {
                std::ofstream log(std::string(std::getenv("KQ9E_UI_SHOT")) + ".layout.txt");
                int overlaps = 0;
                int text_outside_content = 0;
                log << "scene=" << std::getenv("KQ9E_UI_SCENE") << " items=" << g_debug_items.size() << "\n";
                for (size_t i = 0; i < g_debug_items.size(); ++i) {
                    const auto& a = g_debug_items[i].second;
                    if (g_debug_items[i].first.rfind("text:", 0) == 0 && g_debug_content_valid &&
                        (a.min.x < g_debug_content.min.x || a.max.x > g_debug_content.max.x))
                    {
                        ++text_outside_content;
                        log << "TEXT_OUTSIDE " << g_debug_items[i].first << " item=" << a.min.x << "," << a.max.x
                            << " content=" << g_debug_content.min.x << "," << g_debug_content.max.x << "\n";
                    }
                    for (size_t j = i + 1; j < g_debug_items.size(); ++j) {
                        const auto& b = g_debug_items[j].second;
                        if (a.min.x < b.max.x && a.max.x > b.min.x &&
                            a.min.y < b.max.y && a.max.y > b.min.y) {
                            ++overlaps;
                            log << "UI_ITEM_OVERLAP " << g_debug_items[i].first << " " << a.min.x << "," << a.min.y
                                << "-" << a.max.x << "," << a.max.y << " " << g_debug_items[j].first << " "
                                << b.min.x << "," << b.min.y << "-" << b.max.x << "," << b.max.y << "\n";
                        }
                    }
                }
                log << "OVERLAP_COUNT=" << overlaps << "\n";
                log << "text_outside_content=" << text_outside_content << "\n";
            }
            if (online.open) online.draw();
            if (is_game_hint_scene) {
                draw_message();
                draw_game_swap_hint();
                const bool toast_visible = message_toast_drawn;
                const float hint_bottom = game_hint_pos.y + game_hint_size.y;
                const float toast_top = message_toast_pos.y;
                const float hint_top = game_hint_pos.y;
                const float hint_right = game_hint_pos.x + game_hint_size.x;
                const float toast_right = message_toast_pos.x + message_toast_size.x;
                const bool overlap = toast_visible && game_hint_drawn &&
                    game_hint_pos.x < toast_right && hint_right > message_toast_pos.x &&
                    hint_top < message_toast_pos.y + message_toast_size.y && hint_bottom > toast_top;
                std::ofstream report(out_path + ".layout.txt");
                report << "OVERLAP_COUNT=" << (!game_hint_drawn || (toast_visible && overlap) ? 1 : 0)
                       << "\ntext_outside_content=0\noutside_safe=0\n"
                       << "hint_rect=" << game_hint_pos.x << "," << hint_top << ","
                       << hint_right << "," << hint_bottom << "\n"
                       << "toast_rect=" << message_toast_pos.x << "," << message_toast_pos.y << ","
                       << toast_right << "," << message_toast_pos.y + message_toast_size.y << "\n";
            }
            static bool logged_fonts = false;
            if (!logged_fonts && std::getenv("KQ9E_UI_SHOT")) {
                logged_fonts = true;
                int measured_w = (int)std::lround(ImGui::CalcTextSize("Whole-number scaling only (sharpest)").x);
                std::fprintf(stderr, "ui: scale=%d body=%dpx heading=%dpx mono=%dpx measured=%dpx\n",
                    ui_scale,
                    (int)std::lround(ImGui::GetFontSize()),
                    (int)std::lround(kq9e::font_heading()->FontSize),
                    (int)std::lround(kq9e::font_mono()->FontSize),
                    measured_w);
            }
        };
        kq9e::ui_shot::capture(window, renderer, out_path, 5, draw_frame);
    }

    bool fail(const char* what) {
#ifdef __PROSPERO__
        log(std::string("fatal: ") + what + " (" + SDL_GetError() + ")");
#else
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kTitle, (std::string(what) + ": " + SDL_GetError()).c_str(), window);
#endif
        return false;
    }

    void notify(const std::string& text) {
        message = text;
        message_until = SDL_GetTicksNS() + 4'000'000'000ull;
    }

    // ---- settings ----

    void apply_settings() {
        settings.volume = std::clamp(settings.volume, 0, 100);
        settings.music_volume = std::clamp(settings.music_volume, 0, 100);
        settings.sfx_volume = std::clamp(settings.sfx_volume, 0, 100);
        settings.low_health_volume = std::clamp(settings.low_health_volume, 0, 100);
        settings.filter = std::clamp(settings.filter, 0, int(kq9e::ScreenFilter::Count) - 1);
        settings.filter_strength = std::clamp(settings.filter_strength, 0, 100);
        settings.screen_gap = std::clamp(settings.screen_gap, 0, 96);
        if (audio) SDL_SetAudioStreamGain(audio, settings.mute ? 0.f : settings.volume / 100.f);
        if (rt) rt->set_audio_gains(settings.music_volume, settings.sfx_volume, settings.low_health_volume);
        const bool fs_now = SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN;
        if (fs_now != settings.fullscreen) SDL_SetWindowFullscreen(window, settings.fullscreen);
    }

    void clamp_window_to_display() {
        const SDL_DisplayID display = SDL_GetDisplayForWindow(window);
        SDL_Rect usable{};
        if (display && SDL_GetDisplayUsableBounds(display, &usable)) {
            const int min_w = std::min(256, usable.w);
            const int min_h = std::min(214, usable.h);
            int w = 0, h = 0;
            SDL_GetWindowSize(window, &w, &h);
            SDL_SetWindowSize(window, std::clamp(w, min_w, std::max(min_w, usable.w)),
                              std::clamp(h, min_h, std::max(min_h, usable.h)));
            SDL_GetWindowSize(window, &w, &h);
            int x = 0, y = 0;
            SDL_GetWindowPosition(window, &x, &y);
            x = std::clamp(x, usable.x, usable.x + usable.w - std::min(w, usable.w));
            y = std::clamp(y, usable.y, usable.y + usable.h - std::min(h, usable.h));
            SDL_SetWindowPosition(window, x, y);
        }
    }

    void refresh_display_scale() {
        float scale = SDL_GetWindowDisplayScale(window);
        if (!(scale > 0.5f)) scale = 1.f;
        if (std::abs(scale - ui_display_scale) < 0.01f) {
            clamp_window_to_display();
            return;
        }
        ImGui_ImplSDLRenderer3_DestroyDeviceObjects();
        ImGuiIO& io = ImGui::GetIO();
        io.Fonts->Clear();
        io.FontDefault = nullptr;
        ImGui::StyleColorsDark();
        kq9e::apply_theme();
        ImGui::GetStyle().ScaleAllSizes(scale);
        kq9e::init_fonts(scale, base);
        io.FontGlobalScale = (1.f / kq9e::font_supersample()) / std::max(1.f, SDL_GetWindowPixelDensity(window));
        ImGui_ImplSDLRenderer3_CreateDeviceObjects();
        ui_display_scale = scale;
        clamp_window_to_display();
    }

    void settings_changed() {
        apply_settings();
        if (!kq9e::save_settings(settings_path, settings)) notify(kq9e::tr("Could not write settings.ini"));
    }

    void set_layout(kq9e::Layout l) {
        if (settings.layout == l) return;
        settings.layout = l;
        if (!settings.fullscreen && !settings.console_ui) {
            // 2x the layout's native size, plus the menu bar.
            int w = 512, h = 768;
            if (l == kq9e::Layout::SideBySide) w = 1024, h = 384;
            if (l == kq9e::Layout::Single) w = 512, h = 384;
            if (l == kq9e::Layout::LargeSmall) w = 683, h = 384;
            SDL_SetWindowSize(window, w, h + int(ImGui::GetFrameHeight()));
        }
        settings_changed();
    }

    // ---- saves ----

    void backup_save(const char* why) {
        std::error_code ec;
        if (!fs::exists(save_path, ec)) return;
        fs::create_directories(backup_dir, ec);
        fs::copy_file(save_path, backup_dir / ("kq9e-" + timestamp() + "-" + why + ".sav"), fs::copy_options::overwrite_existing, ec);
        std::vector<fs::path> all;
        for (auto& e : fs::directory_iterator(backup_dir, ec))
            if (e.path().extension() == ".sav") all.push_back(e.path());
        std::sort(all.begin(), all.end());  // names start with the time
        for (size_t i = 0; i + kBackupsKept < all.size(); i++) fs::remove(all[i], ec);
    }

    void start_import_dialog() {
        static const SDL_DialogFileFilter filters[] = {{"Save files", "sav;bin"}, {"All files", "*"}};
        void* request = begin_dialog(dialog, DlgImport);
        if (request) SDL_ShowOpenFileDialog(dialog_done, request, window, filters, 2, nullptr, false);
    }

    void start_export_dialog() {
        static const SDL_DialogFileFilter filters[] = {{"Save files", "sav"}};
        void* request = begin_dialog(dialog, DlgExport);
        if (!request) return;
        const std::string def = kq9e::path_to_utf8(data_dir / ("FourSwords-" + timestamp() + ".sav"));
        SDL_ShowSaveFileDialog(dialog_done, request, window, filters, 1, def.c_str());
    }

    void poll_dialog() {
        std::string path;
        int kind;
        {
            std::lock_guard<std::mutex> l(dialog->m);
            if (!dialog->ready || dialog->shutting_down) return;
            dialog->ready = false;
            path = dialog->path;
            kind = dialog->kind;
        }
        if (path.empty()) return;  // cancelled
        std::error_code ec;
        if (kind == DlgExport) {
            if (!fs::exists(save_path, ec)) return notify(kq9e::tr("There is no save yet."));
            fs::path out = kq9e::path_from_utf8(path);
            if (out.extension().empty()) out += ".sav";
            fs::copy_file(save_path, out, fs::copy_options::overwrite_existing, ec);
            notify(ec ? (std::string(kq9e::tr("Export failed: ")) + ec.message()) : (std::string(kq9e::tr("Save exported to ")) + kq9e::path_to_utf8(out.filename())));
        } else if (kind == DlgImport) {
            const fs::path selected = kq9e::path_from_utf8(path);
            const auto size = fs::file_size(selected, ec);
            const auto cur = fs::exists(save_path) ? fs::file_size(save_path, ec) : 0;
            if (ec || size == 0) return notify(kq9e::tr("That file could not be read."));
            if (cur && size != cur) return notify(kq9e::tr("That is not a Four Swords save (wrong size)."));
            import_path = selected;
            confirm = Confirm::Import;
        }
    }

    // Applies a confirmed import / delete / restart: writes the files, then restarts the program.
    void do_confirmed(Confirm what) {
        if (what == Confirm::Import) {
            backup_save("before-import");
            const std::vector<uint8_t> data = read_file(import_path);
            if (data.empty() || !write_file(save_path, data)) return notify(kq9e::tr("Import failed."));
        } else if (what == Confirm::Delete) {
            backup_save("before-delete");
            std::error_code ec;
            fs::remove(save_path, ec);
        }
        restart = true;
    }

    // ---- layout and input ----

    bool menu_visible() const {
        if (settings.console_ui) return false;
        if (!settings.fullscreen) return true;
        if (menu_forced || show_prefs || show_about || show_mods || online.open || confirm != Confirm::None) return true;
        float mx, my;
        SDL_GetMouseState(&mx, &my);
        return my < 32.f;
    }

    // Screen rectangles for the layout. The "first" screen (top, or bottom when swapped) is the upper / left / big one.
    void layout() {
        int w, h;
        SDL_GetRenderOutputSize(renderer, &w, &h);
        const float top = menu_height_px;
        h = std::max(1, h - int(top));
        const float gap = float(settings.screen_gap);
        constexpr float kSmall = 1.f / 3.f;  // Large + small: size of the small screen
        float sw = 256.f, sh = 384.f + gap;
        switch (settings.layout) {
        case kq9e::Layout::SideBySide: sw = 512.f + gap, sh = 192.f; break;
        case kq9e::Layout::Single: sw = 256.f, sh = 192.f; break;
        case kq9e::Layout::LargeSmall: sw = 256.f * (1 + kSmall), sh = 192.f; break;
        default: break;
        }
        float scale = std::min(w / sw, h / sh);
        if (settings.integer_scale && scale >= 1.f) scale = std::floor(scale);
        const float ox = std::floor((w - sw * scale) / 2), oy = top + std::floor((h - sh * scale) / 2);
        SDL_FRect first{ox, oy, 256 * scale, 192 * scale}, second{};
        switch (settings.layout) {
        case kq9e::Layout::SideBySide: second = {ox + (256 + gap) * scale, oy, 256 * scale, 192 * scale}; break;
        case kq9e::Layout::Single: second = {0, 0, 0, 0}; break;  // hidden
        case kq9e::Layout::LargeSmall:
            second = {ox + 256 * scale, oy + 192 * scale * (1 - kSmall), 256 * scale * kSmall, 192 * scale * kSmall};
            break;
        default: second = {ox, oy + (192 + gap) * scale, 256 * scale, 192 * scale}; break;
        }
        const bool swapped = settings.swap_screens != console_flip_screen;
        top_rect = swapped ? second : first;
        bottom_rect = swapped ? first : second;
    }

    void swap_screens() {
        settings.swap_screens = !settings.swap_screens;
        settings_changed();
    }

    void cycle_layout() { set_layout(kq9e::Layout((int(settings.layout) + 1) % kq9e::kLayoutCount)); }

    // Window coordinates -> bottom-screen pixel, or false.
    bool to_touch(float x, float y, int& tx, int& ty) {
        float px = x, py = y;
        SDL_RenderCoordinatesFromWindow(renderer, x, y, &px, &py);
        if (px < bottom_rect.x || py < bottom_rect.y || px >= bottom_rect.x + bottom_rect.w || py >= bottom_rect.y + bottom_rect.h)
            return false;
        tx = std::clamp(int((px - bottom_rect.x) * 256 / bottom_rect.w), 0, 255);
        ty = std::clamp(int((py - bottom_rect.y) * 192 / bottom_rect.h), 0, 191);
        return true;
    }

    uint32_t key_buttons() const {
        uint32_t k = 0;
        int n = 0;
        const bool* state = SDL_GetKeyboardState(&n);
        for (int b = 0; b < kq9e::BtnCount; b++) {
            const SDL_Scancode sc = SDL_GetScancodeFromKey(settings.keys[b], nullptr);
            if (sc != SDL_SCANCODE_UNKNOWN && sc < n && state[sc]) k |= kq9e::button_info(b).mask;
        }
        return k;
    }

    uint32_t pad_buttons() const {
        uint32_t k = 0;
        for (SDL_Gamepad* p : pads) {
            for (int b = 0; b < kq9e::BtnCount; b++) {
                const kq9e::PadInput in = settings.pad[b];
                bool on = false;
                if (in.kind == kq9e::PadInput::Button) on = SDL_GetGamepadButton(p, SDL_GamepadButton(in.index));
                if (in.kind == kq9e::PadInput::Trigger) on = SDL_GetGamepadAxis(p, SDL_GamepadAxis(in.index)) > 16000;
                if (on) k |= kq9e::button_info(b).mask;
            }
            if (settings.stick_moves) {
                const Sint16 ax = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX), ay = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY);
                if (ax < -16000) k |= ntr::KeyLeft;
                if (ax > 16000) k |= ntr::KeyRight;
                if (ay < -16000) k |= ntr::KeyUp;
                if (ay > 16000) k |= ntr::KeyDown;
            }
        }
        return k;
    }

    static kq9e::console_ui::ControllerKind console_controller_kind(SDL_GamepadType type) {
        using K=kq9e::console_ui::ControllerKind;
        switch(type) {
        case SDL_GAMEPAD_TYPE_XBOX360: return K::Xbox360;
        case SDL_GAMEPAD_TYPE_XBOXONE: return K::XboxOne;
        case SDL_GAMEPAD_TYPE_PS3: return K::Ps3;
        case SDL_GAMEPAD_TYPE_PS4: return K::Ps4;
        case SDL_GAMEPAD_TYPE_PS5: return K::Ps5;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: return K::SwitchPro;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT: return K::SwitchJoyconLeft;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: return K::SwitchJoyconRight;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return K::SwitchJoyconPair;
        default: return K::Unknown;
        }
    }

    uint32_t console_pad_buttons() const {
        using namespace kq9e::console_ui;
        const uint32_t face_mask=kq9e::button_info(kq9e::BtnA).mask|kq9e::button_info(kq9e::BtnB).mask|
            kq9e::button_info(kq9e::BtnX).mask|kq9e::button_info(kq9e::BtnY).mask;
        uint32_t result=pad_buttons()&~face_mask;
        for(SDL_Gamepad* pad:pads) {
            const ControllerFamily family=classify_controller(console_controller_kind(SDL_GetGamepadType(pad)));
            const auto press=[&](FacePosition pos,SDL_GamepadButton physical) {
                if(!SDL_GetGamepadButton(pad,physical)) return;
                const ConsoleButton action=console_button_for_face(family,pos);
                const int slot=action==ConsoleButton::Confirm?kq9e::BtnA:action==ConsoleButton::Back?kq9e::BtnB:
                    action==ConsoleButton::X?kq9e::BtnX:kq9e::BtnY;
                result|=kq9e::button_info(slot).mask;
            };
            press(FacePosition::South,SDL_GAMEPAD_BUTTON_SOUTH);
            press(FacePosition::East,SDL_GAMEPAD_BUTTON_EAST);
            press(FacePosition::West,SDL_GAMEPAD_BUTTON_WEST);
            press(FacePosition::North,SDL_GAMEPAD_BUTTON_NORTH);
        }
        return result;
    }

    void set_console_hint_mode() {
        using namespace kq9e::console_ui;
        InputSource source=console_input_source;
        ControllerFamily family=console_controller_family;
        if(const char* forced=std::getenv("KQ9E_UI_PAD")) {
            const std::string mode(forced);
            if(mode=="keyboard") source=InputSource::Keyboard;
            else {
                source=InputSource::Gamepad;
                family=mode=="playstation"?ControllerFamily::PlayStation:
                    mode=="nintendo"?ControllerFamily::Nintendo:
                    mode=="xbox"?ControllerFamily::Xbox:ControllerFamily::Generic;
            }
        }
        std::array<std::string,kq9e::BtnCount> keys;
        for(int i=0;i<kq9e::BtnCount;++i) {
            const char* name=settings.keys[size_t(i)]==SDLK_UNKNOWN?"":SDL_GetKeyName(settings.keys[size_t(i)]);
            keys[size_t(i)]=name?name:"";
        }
        set_input_hints(source,family,keys);
    }

    bool physical_pad_button(SDL_GamepadButton button) const {
        for (SDL_Gamepad* p : pads)
            if (SDL_GetGamepadButton(p, button)) return true;
        return false;
    }

    bool physical_trigger(SDL_GamepadAxis axis) const {
        for (SDL_Gamepad* p : pads)
            if (SDL_GetGamepadAxis(p, axis) > 16000) return true;
        return false;
    }

    void activate_console_item(kq9e::console_ui::Action action) {
        using kq9e::console_ui::Action;
        const char* action_name = action == Action::Play ? "Play" :
            action == Action::Online ? "Online" : action == Action::Preferences ? "Preferences" : nullptr;
        if (action_name) log(std::string("console home: ") + action_name);
        switch (action) {
        case Action::Play:
            console_home = false;
            suppress_game_input_frame = true;
            break;
        case Action::Online:
            console_online_dialog={};
            console_online = true;
            console_room_selection = 0;
            online.refresh_rooms();
            break;
        case Action::Preferences:
            if (settings.console_ui) open_console_prefs(int(kq9e::console_ui::PrefTab::Video));
            else show_prefs = true;
            break;
        default: break;  // Quit requires the hold gesture.
        }
    }

    void open_console_prefs(int tab) {
        log("console preferences: opened");
        console_prefs.selection = 0;
        console_prefs.tab = tab;
        console_prefs_open = true;
    }

    void close_console_prefs() {
        if (console_prefs_open) log("console preferences: closed");
        console_prefs_open = false;
        capture_key = capture_pad = -1;
#ifdef __PROSPERO__
        console_osk_open = false;
#endif
    }

    void open_online_dialog(kq9e::console_ui::OnlineDialog dialog) {
        console_online_dialog = {};
        console_online_dialog.dialog = dialog;
        console_online_dialog.prior_notice = online.snapshot().notice;
        if (dialog == kq9e::console_ui::OnlineDialog::RelayForm)
            std::snprintf(console_online_dialog.relay_port.data(), console_online_dialog.relay_port.size(), "%d", 27400);
        if (dialog == kq9e::console_ui::OnlineDialog::CreateRoom)
            std::snprintf(console_online_dialog.room_name.data(), console_online_dialog.room_name.size(), "My room");
        if (dialog == kq9e::console_ui::OnlineDialog::Password)
            console_online_dialog.prior_notice = online.snapshot().notice;
    }

    void close_online_dialog(kq9e::console_ui::OnlineDialog next = kq9e::console_ui::OnlineDialog::None) {
        if(console_text_input) SDL_StopTextInput(window);
        console_text_input=false;
        console_online_dialog.dialog = next;
        console_online_dialog.error.clear();
        console_online_dialog.request_sent = false;
        console_online_dialog.request_started_ms = 0;
        console_online_dialog.chat_editing = false;
#ifdef __PROSPERO__
        console_osk_open=false; console_osk_row=0; console_osk_col=0; console_osk_shift=false;
#endif
    }

    void leave_console_online_page() {
        if(console_text_input) SDL_StopTextInput(window);
        console_text_input=false;
        console_online_dialog={};
        console_online=false;
#ifdef __PROSPERO__
        console_osk_open=false; console_osk_row=0; console_osk_col=0; console_osk_shift=false;
#endif
    }

    void sync_console_text_input() {
        const auto dialog=console_online_dialog.dialog;
        const bool dialog_wants=console_online_dialog.field_active &&
            (dialog==kq9e::console_ui::OnlineDialog::RelayForm ||
             dialog==kq9e::console_ui::OnlineDialog::CreateRoom ||
             dialog==kq9e::console_ui::OnlineDialog::Password);
        const bool room_chat_wants=console_online && dialog==kq9e::console_ui::OnlineDialog::None &&
            online.snapshot().in_room && console_online_dialog.chat_editing;
        const bool wants=dialog_wants||room_chat_wants;
        if(wants&&!console_text_input) { SDL_StartTextInput(window); console_text_input=true;
#ifdef __PROSPERO__
            console_osk_open=true; console_osk_row=0; console_osk_col=0; console_osk_shift=false;
#endif
        }
        else if(!wants&&console_text_input) { SDL_StopTextInput(window); console_text_input=false;
#ifdef __PROSPERO__
            console_osk_open=false;
#endif
        }
    }

    bool tick_online_dialog(const kq9e::OnlineSnapshot& snap, uint32_t keys, uint32_t prior,
                            uint32_t a, uint32_t b, uint32_t x, uint32_t y,
                            uint32_t up, uint32_t down, uint32_t start) {
        using kq9e::console_ui::OnlineDialog;
        auto& d = console_online_dialog;
        if(d.dialog == OnlineDialog::None) {
            if((keys&x)&&!(prior&x)) { open_online_dialog(OnlineDialog::Relays); return true; }
            if((keys&y)&&!(prior&y)) { open_online_dialog(OnlineDialog::CreateRoom); return true; }
            if((keys&a)&&!(prior&a)&&console_room_selection>=0&&console_room_selection<int(snap.rooms.size())) {
                const auto& room=snap.rooms[size_t(console_room_selection)];
                if(room.locked) { online.prepare_password_room(console_room_selection); open_online_dialog(OnlineDialog::Password); return true; }
                if(!room.playing) online.join_room(console_room_selection);
                return true;
            }
            return false;
        }
        const bool enter=ImGui::IsKeyPressed(ImGuiKey_Enter,false)||ImGui::IsKeyPressed(ImGuiKey_KeypadEnter,false);
        const bool escape=ImGui::IsKeyPressed(ImGuiKey_Escape,false);
        const auto pressed=[&](uint32_t mask) { return (keys&mask)&&!(prior&mask); };
        const bool cancel=pressed(b)||escape;
        if(cancel) {
            if(d.dialog==OnlineDialog::RelayForm) close_online_dialog(OnlineDialog::Relays);
            else if(d.dialog==OnlineDialog::DeleteRelay) close_online_dialog(OnlineDialog::Relays);
            else close_online_dialog();
            return true;
        }
        if(d.request_sent) {
            switch(kq9e::console_ui::request_progress(snap.in_room,snap.notice,d.prior_notice,
                                                      SDL_GetTicks(),d.request_started_ms)) {
            case kq9e::console_ui::RequestProgress::Succeeded:
                close_online_dialog();
                return true;
            case kq9e::console_ui::RequestProgress::Failed:
                d.error=snap.notice;
                d.request_sent=false;
                d.request_started_ms=0;
                break;
            case kq9e::console_ui::RequestProgress::TimedOut:
                d.error="No response from relay.";
                d.request_sent=false;
                d.request_started_ms=0;
                break;
            case kq9e::console_ui::RequestProgress::Pending:
                break;
            }
        }
        const bool confirm=pressed(a)||enter;
        if(d.dialog==OnlineDialog::Relays) {
            const int count=int(snap.relays.size());
            if(pressed(up)) d.selection=kq9e::console_ui::step_dialog_selection(d.selection,-1,count);
            if(pressed(down)) d.selection=kq9e::console_ui::step_dialog_selection(d.selection,1,count);
            if(confirm&&count) { online.select_relay(d.selection); close_online_dialog(); }
            else if(pressed(x)) {
                d.edit_index=-1; d.relay_name.fill(0); d.relay_host.fill(0);
                std::snprintf(d.relay_port.data(),d.relay_port.size(),"27400");
                d.focus=0; d.applied_focus=-1;
                close_online_dialog(OnlineDialog::RelayForm);
            } else if(pressed(y)&&count&&d.selection>=0&&d.selection<count) {
                const auto& r=snap.relays[size_t(d.selection)];
                if(r.official) d.error=kq9e::console_ui::kOfficialRelayNotice;
                else {
                    d.edit_index=d.selection;
                    d.focus=0; d.applied_focus=-1;
                    std::snprintf(d.relay_name.data(),d.relay_name.size(),"%s",r.name.c_str());
                    std::snprintf(d.relay_host.data(),d.relay_host.size(),"%s",r.host.c_str());
                    std::snprintf(d.relay_port.data(),d.relay_port.size(),"%u",unsigned(r.port));
                    close_online_dialog(OnlineDialog::RelayForm);
                }
            } else if(pressed(start)&&count&&d.selection>=0&&d.selection<count) {
                if(snap.relays[size_t(d.selection)].official) d.error=kq9e::console_ui::kOfficialRelayNotice;
                else if(count==1) d.error="Keep at least one relay.";
                else if(kq9e::console_ui::relay_delete_needs_confirmation(count))
                    close_online_dialog(OnlineDialog::DeleteRelay);
            }
        } else if(d.dialog==OnlineDialog::DeleteRelay) {
            if(confirm) {
                const int count=int(snap.relays.size());
                if(count<=1) {
                    d.error="Keep at least one relay.";
                    close_online_dialog(OnlineDialog::Relays);
                } else {
                    online.remove_relay(d.selection);
                    d.selection=std::min(d.selection,count-2);
                    close_online_dialog(OnlineDialog::Relays);
                }
            }
        } else if(d.dialog==OnlineDialog::RelayForm) {
            if(pressed(up)) { d.focus=kq9e::console_ui::step_dialog_field(d.focus,-1,3);
#ifdef __PROSPERO__
                if(console_text_input) console_osk_open=true;
#endif
            }
            if(pressed(down)) { d.focus=kq9e::console_ui::step_dialog_field(d.focus,1,3);
#ifdef __PROSPERO__
                if(console_text_input) console_osk_open=true;
#endif
            }
            if(confirm) {
                char* end=nullptr; const long port=std::strtol(d.relay_port.data(),&end,10);
                const bool valid=end!=d.relay_port.data()&&*end=='\0'&&port>=1&&port<=65535&&
                    kq9e::console_ui::valid_relay_form(d.relay_name.data(),d.relay_host.data(),int(port));
                if(!valid) d.error="Enter a name, address and port from 1 to 65535.";
                else {
                    const bool saved=d.edit_index<0
                        ? online.add_relay(d.relay_name.data(),d.relay_host.data(),int(port))
                        : online.save_relay(d.edit_index,d.relay_name.data(),d.relay_host.data(),int(port));
                    if(saved) close_online_dialog(OnlineDialog::Relays);
                    else d.error="Could not save relay.";
                }
            }
        } else if(d.dialog==OnlineDialog::CreateRoom||d.dialog==OnlineDialog::Password) {
            const int fields=d.dialog==OnlineDialog::CreateRoom?2:1;
            if(pressed(up)) { d.focus=kq9e::console_ui::step_dialog_field(d.focus,-1,fields);
#ifdef __PROSPERO__
                if(console_text_input) console_osk_open=true;
#endif
            }
            if(pressed(down)) { d.focus=kq9e::console_ui::step_dialog_field(d.focus,1,fields);
#ifdef __PROSPERO__
                if(console_text_input) console_osk_open=true;
#endif
            }
            if(confirm&&!d.request_sent) {
                d.prior_notice=snap.notice;
                d.error.clear();
                if(kq9e::console_ui::relay_state(snap.relay_ok,snap.relay_failed,
                                                snap.relay_heard,snap.relay_silent_ms)==
                   kq9e::console_ui::RelayState::Unreachable)
                    d.error="Not connected to a relay.";
                else if(d.dialog==OnlineDialog::CreateRoom&&!d.room_name[0]) d.error="Enter a room name.";
                else {
                    if(d.dialog==OnlineDialog::CreateRoom)
                        online.create_room(d.room_name.data(),d.password.data());
                    else online.join_room_password(d.password.data());
                    d.request_sent=true;
                    d.request_started_ms=SDL_GetTicks();
                }
            }
        }
        return true;
    }

    void tick_console_ui() {
        if (!settings.console_ui) return;
        if (capture_key >= 0 || capture_pad >= 0) {
            const uint32_t now = SDL_GetTicks();
            const bool esc_down = SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_ESCAPE];
            const bool pad_cancel_down = console_cancel_candidate.kind == kq9e::PadInput::Button;
            if ((esc_down || pad_cancel_down) && console_cancel_hold.update(true, now)) {
                capture_key = capture_pad = -1;
                console_cancel_candidate = {};
                console_cancel_hold.update(false, now);
            }
            console_prefs_input = {};
            console_last_keys = (ImGui::GetIO().WantTextInput ? 0 : key_buttons()) | console_pad_buttons();
            return;
        }
        const uint32_t keys = (ImGui::GetIO().WantTextInput ? 0 : key_buttons()) | console_pad_buttons();
        const uint32_t a = kq9e::button_info(kq9e::BtnA).mask;
        const uint32_t b = kq9e::button_info(kq9e::BtnB).mask;
        const uint32_t x_button = kq9e::button_info(kq9e::BtnX).mask;
        const uint32_t y_button = kq9e::button_info(kq9e::BtnY).mask;
        const uint32_t left = kq9e::button_info(kq9e::BtnLeft).mask;
        const uint32_t right = kq9e::button_info(kq9e::BtnRight).mask;
        const uint32_t up = kq9e::button_info(kq9e::BtnUp).mask;
        const uint32_t down = kq9e::button_info(kq9e::BtnDown).mask;
        const uint32_t start = kq9e::button_info(kq9e::BtnStart).mask;
        const uint32_t select = kq9e::button_info(kq9e::BtnSelect).mask;
        if (console_prefs_open) {
#ifdef __PROSPERO__
            if ( (console_prefs_edit != CPE_None)  && console_osk_open) {
                const auto osk_pressed = [&](uint32_t mask) { return (keys & mask) && !(console_last_keys & mask); };
                if (osk_pressed(up)) {
                    console_osk_row = (console_osk_row + 4) % 5;
                    if (console_osk_col >= kConsoleOskRowLens[console_osk_row]) console_osk_col = kConsoleOskRowLens[console_osk_row] - 1;
                }
                if (osk_pressed(down)) {
                    console_osk_row = (console_osk_row + 1) % 5;
                    if (console_osk_col >= kConsoleOskRowLens[console_osk_row]) console_osk_col = kConsoleOskRowLens[console_osk_row] - 1;
                }
                if (osk_pressed(left)) {
                    const int n = kConsoleOskRowLens[console_osk_row];
                    console_osk_col = (console_osk_col - 1 + n) % n;
                }
                if (osk_pressed(right)) {
                    const int n = kConsoleOskRowLens[console_osk_row];
                    console_osk_col = (console_osk_col + 1) % n;
                }
                auto osk_type_char = [&](char c) {
                    if (console_osk_shift && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
                    if (console_prefs_edit == CPE_PlayerName) {
                        settings.player_name = kq9e::truncate_utf8(settings.player_name + std::string(1, c), 16);
                        kq9e::net::set_player_name(settings.player_name);
                        settings_changed();
                    } else if (console_prefs_edit == CPE_RaUser) {
                        std::string cur = ra_user_buf.data();
                        cur = kq9e::truncate_utf8(cur + std::string(1, c), 63);
                        std::snprintf(ra_user_buf.data(), ra_user_buf.size(), "%s", cur.c_str());
                    } else if (console_prefs_edit == CPE_RaPass) {
                        std::string cur = ra_pass_buf.data();
                        cur = kq9e::truncate_utf8(cur + std::string(1, c), 63);
                        std::snprintf(ra_pass_buf.data(), ra_pass_buf.size(), "%s", cur.c_str());
                    }
                };
                auto osk_backspace = [&]() {
                    if (console_prefs_edit == CPE_PlayerName) {
                        if (!settings.player_name.empty()) {
                            size_t start = settings.player_name.size() - 1;
                            while (start > 0 && (static_cast<unsigned char>(settings.player_name[start]) & 0xC0) == 0x80) --start;
                            settings.player_name.erase(start);
                            kq9e::net::set_player_name(settings.player_name);
                            settings_changed();
                        }
                    } else {
                        char* buf = (console_prefs_edit == CPE_RaUser) ? ra_user_buf.data() : ra_pass_buf.data();
                        std::string cur = buf;
                        if (!cur.empty()) {
                            size_t start = cur.size() - 1;
                            while (start > 0 && (static_cast<unsigned char>(cur[start]) & 0xC0) == 0x80) --start;
                            cur.erase(start);
                            std::snprintf(buf, 64, "%s", cur.c_str());
                        }
                    }
                };
                auto osk_space = [&]() {
                    if (console_prefs_edit == CPE_PlayerName) {
                        settings.player_name = kq9e::truncate_utf8(settings.player_name + std::string(" "), 16);
                        kq9e::net::set_player_name(settings.player_name);
                        settings_changed();
                    } else {
                        char* buf = (console_prefs_edit == CPE_RaUser) ? ra_user_buf.data() : ra_pass_buf.data();
                        std::string cur = buf;
                        cur = kq9e::truncate_utf8(cur + std::string(" "), 63);
                        std::snprintf(buf, 64, "%s", cur.c_str());
                    }
                };
                const uint32_t a = kq9e::button_info(kq9e::BtnA).mask;
                const uint32_t b = kq9e::button_info(kq9e::BtnB).mask;
                const uint32_t x = kq9e::button_info(kq9e::BtnX).mask;
                const uint32_t y = kq9e::button_info(kq9e::BtnY).mask;
                const uint32_t start = kq9e::button_info(kq9e::BtnStart).mask;
                if (osk_pressed(a)) {
                    if (console_osk_row < 4) {
                        osk_type_char(kConsoleOskRows[console_osk_row][console_osk_col]);
                    } else {
                        switch (console_osk_col) {
                            case 0: console_osk_shift = !console_osk_shift; break;
                            case 1: osk_space(); break;
                            case 2: osk_backspace(); break;
                            case 3: console_prefs_edit_before.clear(); console_osk_open = false; console_prefs_edit = CPE_None; SDL_StopTextInput(window); break;
                        }
                    }
                }
                if (osk_pressed(x)) osk_backspace();
                if (osk_pressed(y)) osk_space();
                if (osk_pressed(start)) { console_prefs_edit_before.clear(); console_osk_open = false; console_prefs_edit = CPE_None; SDL_StopTextInput(window); }
                if (osk_pressed(b)) {
                    if (console_prefs_edit == CPE_PlayerName) {
                        if (settings.player_name != console_prefs_edit_before) {
                            settings.player_name = console_prefs_edit_before;
                            kq9e::net::set_player_name(settings.player_name);
                            settings_changed();
                        }
                    } else if (console_prefs_edit == CPE_RaUser) {
                        std::snprintf(ra_user_buf.data(), ra_user_buf.size(), "%s", console_prefs_edit_before.c_str());
                    } else if (console_prefs_edit == CPE_RaPass) {
                        std::snprintf(ra_pass_buf.data(), ra_pass_buf.size(), "%s", console_prefs_edit_before.c_str());
                    }
                    console_prefs_edit_before.clear();
                    console_osk_open = false;
                    console_prefs_edit = CPE_None;
                    SDL_StopTextInput(window);
                }
                console_last_keys = keys;
                return;
            }
#endif
            const auto edge = [&](uint32_t mask) { return (keys & mask) && !(console_last_keys & mask); };
            const uint32_t l = kq9e::button_info(kq9e::BtnL).mask;
            const uint32_t r = kq9e::button_info(kq9e::BtnR).mask;
            console_prefs_input =  (console_prefs_edit != CPE_None) 
                ? kq9e::console_ui::PrefInput{0, 0, 0,
                    console_input_source == kq9e::console_ui::InputSource::Gamepad && edge(a),
                    console_input_source == kq9e::console_ui::InputSource::Gamepad && edge(b)}
                : kq9e::console_ui::PrefInput{
                    edge(r) ? 1 : (edge(l) ? -1 : 0),
                    edge(down) ? 1 : (edge(up) ? -1 : 0),
                    edge(right) ? 1 : (edge(left) ? -1 : 0),
                    edge(a),
                    edge(b) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)
                };
            console_last_keys = keys;
            return;
        }
        const bool start_down = (keys & start) != 0;
        const bool select_down = (keys & select) != 0;
        if (console_online && show_prefs) {
            if (((keys & b) && !(console_last_keys & b)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                show_prefs = false;
                suppress_game_input_frame = true;
            }
            console_last_keys = keys;
            return;
        }
        const bool menu_chord = start_down && select_down;
        const bool quit_confirm = console_home && console_selection == int(kq9e::console_ui::Item::Quit) &&
            (((keys & a) != 0) || kq9e::console_ui::quit_card_mouse_down(console_selection));
        const auto events = console_chords.update(physical_pad_button(SDL_GAMEPAD_BUTTON_RIGHT_STICK),
            physical_trigger(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), physical_trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER),
            start_down, select_down, quit_confirm, SDL_GetTicksNS());
        console_quit_progress = events.quit_progress;
        if (events.quit) log("console home: Quit");
        if(settings.layout != kq9e::Layout::Single) console_flip_screen = false;
        else if(!console_home && events.flip_screen) console_flip_screen = !console_flip_screen;
        swallow_start_select = menu_chord;

        if(events.return_home) {
            log("console home: returned by Start+Select");
            if(online.snapshot().in_room) online.leave_room();
            leave_console_online_page();
            console_home=true; online.open=false; console_online=false;
            show_prefs=show_about=show_mods=false; suppress_game_input_frame=true;
            console_last_keys=keys; return;
        }
        if(events.online) {
            if(console_online) leave_console_online_page();
            else {
                console_online_dialog={};
                console_online=true;
                online.refresh_rooms();
            }
            suppress_game_input_frame=true; console_last_keys=keys; return;
        }
        if(console_online) {
#ifdef __PROSPERO__
            if (console_osk_open) {
                const auto osk_pressed = [&](uint32_t mask) { return (keys & mask) && !(console_last_keys & mask); };
                if (osk_pressed(up)) {
                    console_osk_row = (console_osk_row + 4) % 5;
                    if (console_osk_col >= kConsoleOskRowLens[console_osk_row]) console_osk_col = kConsoleOskRowLens[console_osk_row] - 1;
                }
                if (osk_pressed(down)) {
                    console_osk_row = (console_osk_row + 1) % 5;
                    if (console_osk_col >= kConsoleOskRowLens[console_osk_row]) console_osk_col = kConsoleOskRowLens[console_osk_row] - 1;
                }
                if (osk_pressed(left)) {
                    const int n = kConsoleOskRowLens[console_osk_row];
                    console_osk_col = (console_osk_col - 1 + n) % n;
                }
                if (osk_pressed(right)) {
                    const int n = kConsoleOskRowLens[console_osk_row];
                    console_osk_col = (console_osk_col + 1) % n;
                }
                auto osk_type_char = [&](char c) {
                    if (console_osk_shift && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
                    ImGui::GetIO().AddInputCharacter((unsigned int)(unsigned char)c);
                };
                auto osk_backspace = [&]() {
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Backspace, true);
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Backspace, false);
                };
                auto osk_space = [&]() { ImGui::GetIO().AddInputCharacter(' '); };
                if (osk_pressed(a)) {
                    if (console_osk_row < 4) {
                        osk_type_char(kConsoleOskRows[console_osk_row][console_osk_col]);
                    } else {
                        switch (console_osk_col) {
                            case 0: console_osk_shift = !console_osk_shift; break;
                            case 1: osk_space(); break;
                            case 2: osk_backspace(); break;
                            case 3: console_osk_open = false; break;
                        }
                    }
                }
                if (osk_pressed(x_button)) osk_backspace();
                if (osk_pressed(y_button)) osk_space();
                if (osk_pressed(start)) console_osk_open = false;
                if (osk_pressed(b)) console_osk_open = false;
                console_last_keys = keys;
                return;
            }
#endif
            const auto snap=online.snapshot();
            using namespace kq9e::console_ui;
            if(snap.in_room) {
                if(console_online_dialog.dialog!=OnlineDialog::None && console_online_dialog.dialog!=OnlineDialog::LeaveRoom)
                    close_online_dialog();
                if(console_online_dialog.dialog==OnlineDialog::LeaveRoom) {
                    if(((keys&a)&&!(console_last_keys&a))||ImGui::IsKeyPressed(ImGuiKey_Enter,false)) {
                        online.leave_room(); close_online_dialog();
                    }
                    else if(((keys&b)&&!(console_last_keys&b))||ImGui::IsKeyPressed(ImGuiKey_Escape,false))
                        close_online_dialog();
                } else if(console_online_dialog.chat_editing) {
                    if(((keys&a)&&!(console_last_keys&a))||ImGui::IsKeyPressed(ImGuiKey_Enter)) {
                        const std::string message(console_online_dialog.chat.data());
                        if(has_non_space(message)) online.send_chat(message);
                        console_online_dialog.chat.fill(0); console_online_dialog.chat_editing=false;
                    } else if(((keys&b)&&!(console_last_keys&b))||ImGui::IsKeyPressed(ImGuiKey_Escape))
                        console_online_dialog.chat_editing=false;
                } else if(console_online_dialog.dialog==OnlineDialog::None&&
                          (((console_pad_buttons()&start)&&!(console_last_keys&start))||
                           ImGui::IsKeyPressed(ImGuiKey_F1,false))) {
                    open_console_prefs(int(kq9e::console_ui::PrefTab::General));
                } else if((keys&a)&&!(console_last_keys&a)) {
                    console_home=false; leave_console_online_page(); suppress_game_input_frame=true;
                } else if((keys&x_button)&&!(console_last_keys&x_button)) {
                    console_online_dialog.chat_editing=true;
                } else if((keys&y_button)&&!(console_last_keys&y_button)) open_online_dialog(OnlineDialog::LeaveRoom);
                else if((keys&b)&&!(console_last_keys&b)) {
                    leave_console_online_page(); suppress_game_input_frame=true;
                } else if(ImGui::IsKeyPressed(ImGuiKey_PageUp)) ++console_online_dialog.chat_scroll;
                else if(ImGui::IsKeyPressed(ImGuiKey_PageDown)) console_online_dialog.chat_scroll=std::max(0,console_online_dialog.chat_scroll-1);
                console_last_keys=keys; return;
            }
            if(tick_online_dialog(snap,keys,console_last_keys,a,b,x_button,y_button,up,down,start)) {
                console_last_keys=keys; return;
            }
            if((keys&b)&&!(console_last_keys&b)) {
                leave_console_online_page(); suppress_game_input_frame=true; console_last_keys=keys; return;
            }
            if(((console_pad_buttons()&start)&&!(console_last_keys&start))||
               ImGui::IsKeyPressed(ImGuiKey_F1,false)) {
                open_console_prefs(int(kq9e::console_ui::PrefTab::General));
            } else if(((keys&select)&&!(console_last_keys&select))||
                      ImGui::IsKeyPressed(ImGuiKey_R,false)) {
                online.refresh_rooms();
            }
            if((keys&up)&&!(console_last_keys&up)&&!snap.rooms.empty())
                console_room_selection=step_clamped_selection(console_room_selection,-1,int(snap.rooms.size()));
            if((keys&down)&&!(console_last_keys&down)&&!snap.rooms.empty())
                console_room_selection=step_clamped_selection(console_room_selection,1,int(snap.rooms.size()));
            if((keys&a)&&!(console_last_keys&a)&&console_room_selection>=0&&console_room_selection<int(snap.rooms.size())&&
               !snap.rooms[size_t(console_room_selection)].locked&&!snap.rooms[size_t(console_room_selection)].playing)
                online.join_room(console_room_selection);
            console_last_keys=keys; return;
        }
        if (console_home) {
            if ((keys & b) && !(console_last_keys & b) && (show_prefs || online.open)) {
                show_prefs = false;
                online.open = false;
                suppress_game_input_frame = true;
            }
            if (show_prefs || online.open || show_about || show_mods) {
                console_last_keys = keys;
                return;
            }
            if ((keys & left) && !(console_last_keys & left))
                console_selection = kq9e::console_ui::wrap_selection(console_selection - 1);
            if ((keys & right) && !(console_last_keys & right))
                console_selection = kq9e::console_ui::wrap_selection(console_selection + 1);
            if ((keys & a) && !(console_last_keys & a) && !quit_confirm) {
            activate_console_item(kq9e::console_ui::action_for_item(console_selection));
            }
            if (events.quit) quit = true;
        } else {
            // R3 and return-home events are handled before the home/game split above.
        }
        console_last_keys = keys;
    }

    static constexpr float kPadSpeed = 300.f;                     // bottom-screen pixels per full pad width
    static constexpr Uint64 kCursorShowNs = 3'000'000'000ull;

    bool touchpad_pressed() const {
        for (SDL_Gamepad* p : pads)
            if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_TOUCHPAD)) return true;
        return false;
    }

    // Small crosshair on the bottom screen while the touchpad is in use.
    void draw_cursor() {
        if (bottom_rect.w <= 0 || SDL_GetTicksNS() > cursor_until) return;
        const float sx = bottom_rect.w / 256.f, sy = bottom_rect.h / 192.f;
        const float x = bottom_rect.x + (cur_x + 0.5f) * sx, y = bottom_rect.y + (cur_y + 0.5f) * sy;
        const float r = 5.f * sx, t = std::max(1.f, sx);
        const bool down = touchpad_pressed();
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        for (int pass = 0; pass < 2; pass++) {
            const float o = pass == 0 ? t : 0.f;  // dark outline first, then the bright cross
            if (pass == 0) SDL_SetRenderDrawColor(renderer, 0, 0, 0, 200);
            else if (down) SDL_SetRenderDrawColor(renderer, 255, 210, 60, 255);
            else SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            SDL_FRect h{x - r - o, y - t / 2 - o, 2 * r + 2 * o, t + 2 * o}, v{x - t / 2 - o, y - r - o, t + 2 * o, 2 * r + 2 * o};
            SDL_RenderFillRect(renderer, &h);
            SDL_RenderFillRect(renderer, &v);
        }
    }

    bool ui_blocks_game() const {
        return console_home || console_prefs_open || kq9e::console_ui::console_online_blocks_game(settings.console_ui, console_online) ||
               show_prefs || show_about || show_mods || confirm != Confirm::None || capture_key >= 0 ||
               capture_pad >= 0 || dialog->pending || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    }

    // Binds the button being captured on the Controls page. Another button that had the same input gets this one's
    // old input (a swap), so nothing is left doubly bound by accident.
    // Binding slots: the DS buttons, then kSwapSlot ("Swap screens").
    static constexpr int kSwapSlot = kq9e::BtnCount, kSlots = kq9e::BtnCount + 1;
    SDL_Keycode& key_slot(int i) { return i == kSwapSlot ? settings.swap_key : settings.keys[i]; }
    kq9e::PadInput& pad_slot(int i) { return i == kSwapSlot ? settings.swap_pad : settings.pad[i]; }

    void bind_key(SDL_Keycode k) {
        if (kq9e::is_reserved_global_key(k)) {
            notify(kq9e::tr("That key is reserved for a global shortcut."));
            return;
        }
        const int b = capture_key;
        capture_key = -1;
        for (int o = 0; o < kSlots; o++)
            if (o != b && k != SDLK_UNKNOWN && key_slot(o) == k) key_slot(o) = key_slot(b);
        key_slot(b) = k;
        settings_changed();
    }

    void bind_pad(kq9e::PadInput in) {
        if (kq9e::is_reserved_global_pad(in)) {
            notify(kq9e::tr("The gamepad touchpad is reserved for touch input."));
            return;
        }
        const int b = capture_pad;
        capture_pad = -1;
        for (int o = 0; o < kSlots; o++)
            if (o != b && in.kind != kq9e::PadInput::None && pad_slot(o) == in) pad_slot(o) = pad_slot(b);
        pad_slot(b) = in;
        settings_changed();
    }

    // Button names follow the first connected controller (Circle on PlayStation, B on Xbox, ...).
    kq9e::PadFamily pad_family() const {
        return pads.empty() ? kq9e::PadFamily::Generic : kq9e::pad_family(SDL_GetGamepadType(pads.front()));
    }

    // Short form for menus: the pad input up to any " (" note.
    std::string pad_short(kq9e::PadInput in) const {
        std::string l = kq9e::pad_input_label(in, pad_family());
        return l.substr(0, l.find(" ("));
    }

    std::string swap_hint() const {
        std::string s = settings.swap_key == SDLK_UNKNOWN ? "" : SDL_GetKeyName(settings.swap_key);
        if (settings.swap_pad.kind != kq9e::PadInput::None) s += (s.empty() ? "" : " / ") + pad_short(settings.swap_pad);
        return s;
    }

    // log.txt next to the program: controllers seen and touchpad activity, for troubleshooting.
    std::ofstream log_file;
    // Runtime diagnostics can arrive from the emulation thread (and, for a few melonDS callbacks,
    // from one of its own threads) while the UI writes pad lines from the main thread.
    std::mutex log_mutex;
    size_t log_bytes = 0;
    bool log_limit_reached = false;
    bool touchpad_logged = false;
    void log(const std::string& line) {
        std::lock_guard<std::mutex> lock(log_mutex);
        if (!log_file.is_open() || log_limit_reached) return;
        std::ostringstream record;
        record << "[" << std::fixed << std::setprecision(1) << SDL_GetTicks() / 1000.0 << "s] "
               << kq9e::redact_log_line(line) << "\n";
        const std::string text = record.str();
        if (log_bytes + text.size() > kMaxLogBytes) {
            constexpr char note[] = "[log size limit reached; further lines suppressed]\n";
            if (log_bytes + sizeof(note) - 1 <= kMaxLogBytes) {
                log_file.write(note, sizeof(note) - 1);
                log_bytes += sizeof(note) - 1;
                log_file.flush();
            }
            log_limit_reached = true;
            return;
        }
        log_file.write(text.data(), std::streamsize(text.size()));
        log_bytes += text.size();
        log_file.flush();
    }

    void log_pad(SDL_Gamepad* p, const char* what) {
        const char* name = SDL_GetGamepadName(p);
        const SDL_GamepadType t = SDL_GetGamepadType(p);
        char ids[32];
        SDL_snprintf(ids, sizeof ids, "%04x:%04x", SDL_GetGamepadVendor(p), SDL_GetGamepadProduct(p));
        const char* tstr = SDL_GetGamepadStringForType(t);
        std::string mapping_info;
#ifndef __PROSPERO__
        SDL_Joystick* joystick = SDL_GetGamepadJoystick(p);
        char guid[64] = {};
        SDL_GUIDToString(SDL_GetJoystickGUID(joystick), guid, sizeof guid);
        char* mapping = SDL_GetGamepadMapping(p);
        mapping_info = std::string(" | mapping ") + (mapping ? "yes" : "no") + " | guid " + guid;
        SDL_free(mapping);
#endif
        log(std::string(what) + ": " + (name ? name : "?") + " | type " + (tstr ? tstr : "unknown") + " | layout " +
            kq9e::pad_family_name(kq9e::pad_family(t)) + " | usb " + ids + " | touchpads " +
            std::to_string(SDL_GetNumGamepadTouchpads(p)) + mapping_info);
    }

    void log_first_gamepad_input(const SDL_Event& e) {
        if (e.type != SDL_EVENT_GAMEPAD_BUTTON_DOWN && e.type != SDL_EVENT_GAMEPAD_AXIS_MOTION) return;
        const SDL_JoystickID id = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ? e.gbutton.which : e.gaxis.which;
        if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && std::abs(int(e.gaxis.value)) <= 10000) return;
        if (!first_pad_input_logged.insert(id).second) return;
        SDL_Gamepad* source_pad = nullptr;
        for (SDL_Gamepad* pad : pads) if (SDL_GetGamepadID(pad) == id) source_pad = pad;
        std::string control = "input";
        if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            static const char* names[] = {"south", "east", "west", "north", "back", "guide", "start",
                "left stick", "right stick", "left shoulder", "right shoulder", "dpad up",
                "dpad down", "dpad left", "dpad right", "misc1", "right paddle1", "left paddle1",
                "right paddle2", "left paddle2", "touchpad"};
            const int b = int(e.gbutton.button);
            control = std::string("button ") + (b >= 0 && b < int(std::size(names)) ? names[b] : "unknown");
        } else {
            static const char* axes[] = {"leftx", "lefty", "rightx", "righty", "left trigger", "right trigger"};
            const int a = int(e.gaxis.axis);
            control = std::string("axis ") + (a >= 0 && a < int(std::size(axes)) ? axes[a] : "unknown");
        }
        const char* pad_name = source_pad ? SDL_GetGamepadName(source_pad) : nullptr;
        log(std::string("input: first from \"") + (pad_name ? pad_name : "unknown") +
            "\" (id " + std::to_string(id) + "): " + control);
    }

    static const char* safe_key_name(SDL_Keycode key) {
        switch (key) {
        case SDLK_RETURN: return "Return";
        case SDLK_KP_ENTER: return "Keypad Enter";
        case SDLK_ESCAPE: return "Escape";
        case SDLK_TAB: return "Tab";
        case SDLK_BACKSPACE: return "Backspace";
        case SDLK_DELETE: return "Delete";
        case SDLK_UP: return "Up";
        case SDLK_DOWN: return "Down";
        case SDLK_LEFT: return "Left";
        case SDLK_RIGHT: return "Right";
        case SDLK_HOME: return "Home";
        case SDLK_END: return "End";
        case SDLK_PAGEUP: return "Page Up";
        case SDLK_PAGEDOWN: return "Page Down";
        default:
            if (key >= SDLK_F1 && key <= SDLK_F24) return SDL_GetKeyName(key);
            return "(printable)";
        }
    }

    void add_gamepad(SDL_JoystickID id) {
        for (SDL_Gamepad* existing : pads)
            if (SDL_GetGamepadID(existing) == id) return;
        if (SDL_Gamepad* p = SDL_OpenGamepad(id)) {
            pads.push_back(p);
            log_pad(p, "controller connected");
            const char* name = SDL_GetGamepadName(p);
            if (SDL_GetGamepadType(p) == SDL_GAMEPAD_TYPE_PS5 || SDL_GetGamepadType(p) == SDL_GAMEPAD_TYPE_PS4) {
                if (SDL_GetNumGamepadTouchpads(p) == 0)
                    { char _b[256]; std::snprintf(_b, sizeof _b, kq9e::tr("%s: touchpad not available (Steam Input or DS4Windows may be taking it)"), name ? name : "Controller"); notify(_b); }
                else
                    { char _b[256]; std::snprintf(_b, sizeof _b, kq9e::tr("%s: touchpad ready (slide to aim, press to touch)"), name ? name : "Controller"); notify(_b); }
            }
        }
    }

    void enumerate_gamepads() {
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        if (!ids) return;
        for (int i = 0; i < count; ++i) add_gamepad(ids[i]);
        SDL_free(ids);
    }

    // The Swap screens key or pad input went down since the last frame.
    bool swap_pressed() {
        bool on = false;
        int n = 0;
        const bool* state = SDL_GetKeyboardState(&n);
        const SDL_Scancode sc = SDL_GetScancodeFromKey(settings.swap_key, nullptr);
        if (sc != SDL_SCANCODE_UNKNOWN && sc < n && state[sc]) on = true;
        for (SDL_Gamepad* p : pads) {
            const kq9e::PadInput in = settings.swap_pad;
            if (in.kind == kq9e::PadInput::Button && SDL_GetGamepadButton(p, SDL_GamepadButton(in.index))) on = true;
            if (in.kind == kq9e::PadInput::Trigger && SDL_GetGamepadAxis(p, SDL_GamepadAxis(in.index)) > 16000) on = true;
        }
        const bool edge = on && !swap_held;
        swap_held = on;
        return edge;
    }
    bool swap_held = false;

    // Window size is saved once a resize settles (a drag fires many events), and only when windowed.
    bool size_dirty = false;
    Uint64 size_changed_at = 0;

    void save_window_size(bool now = false) {
        if (!size_dirty || (!now && SDL_GetTicks() - size_changed_at < 400)) return;
        size_dirty = false;
        if (settings.fullscreen) return;
        int w = 0, h = 0;
        SDL_GetWindowSize(window, &w, &h);
        if (w == settings.window_w && h == settings.window_h) return;
        settings.window_w = w;
        settings.window_h = h;
        settings_changed();
    }

    void handle_events() {
        last_ui_ms.store(uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count()), std::memory_order_relaxed);
        save_window_size();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (console_prefs_edit != CPE_None) {
                if (e.type == SDL_EVENT_TEXT_INPUT) {
                    if (console_prefs_edit == CPE_PlayerName) {
                        settings.player_name = kq9e::truncate_utf8(settings.player_name + e.text.text, 16);
                        kq9e::net::set_player_name(settings.player_name);
                        settings_changed();
                    } else if (console_prefs_edit == CPE_RaUser) {
                        std::string cur = ra_user_buf.data();
                        cur = kq9e::truncate_utf8(cur + e.text.text, 63);
                        std::snprintf(ra_user_buf.data(), ra_user_buf.size(), "%s", cur.c_str());
                    } else if (console_prefs_edit == CPE_RaPass) {
                        std::string cur = ra_pass_buf.data();
                        cur = kq9e::truncate_utf8(cur + e.text.text, 63);
                        std::snprintf(ra_pass_buf.data(), ra_pass_buf.size(), "%s", cur.c_str());
                    }
                    continue;
                }
                if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                    if (e.key.key == SDLK_BACKSPACE) {
                        if (console_prefs_edit == CPE_PlayerName) {
                            if (!settings.player_name.empty()) {
                                size_t start = settings.player_name.size() - 1;
                                while (start > 0 && (static_cast<unsigned char>(settings.player_name[start]) & 0xC0) == 0x80) --start;
                                settings.player_name.erase(start);
                                kq9e::net::set_player_name(settings.player_name);
                                settings_changed();
                            }
                        } else {
                            char* buf = (console_prefs_edit == CPE_RaUser) ? ra_user_buf.data() : ra_pass_buf.data();
                            std::string cur = buf;
                            if (!cur.empty()) {
                                size_t start = cur.size() - 1;
                                while (start > 0 && (static_cast<unsigned char>(cur[start]) & 0xC0) == 0x80) --start;
                                cur.erase(start);
                                std::snprintf(buf, 64, "%s", cur.c_str());
                            }
                        }
                        continue;
                    }
                    if (e.key.key == SDLK_ESCAPE) {
                        if (console_prefs_edit == CPE_PlayerName) {
                            if (settings.player_name != console_prefs_edit_before) {
                                settings.player_name = console_prefs_edit_before;
                                kq9e::net::set_player_name(settings.player_name);
                                settings_changed();
                            }
                        } else if (console_prefs_edit == CPE_RaUser) {
                            std::snprintf(ra_user_buf.data(), ra_user_buf.size(), "%s", console_prefs_edit_before.c_str());
                        } else if (console_prefs_edit == CPE_RaPass) {
                            std::snprintf(ra_pass_buf.data(), ra_pass_buf.size(), "%s", console_prefs_edit_before.c_str());
                        }
                    }
                    if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER ||
                        e.key.key == SDLK_ESCAPE) {
                        console_prefs_edit_before.clear();
                        console_prefs_edit = CPE_None;
                        SDL_StopTextInput(window);
                        continue;
                    }
                }
            }
            // Rebinding comes first: the pressed key or button must not also drive the menus.
            const bool console_capture = settings.console_ui && console_prefs_open;
            if (console_capture && (capture_key >= 0 || capture_pad >= 0) &&
                e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_ESCAPE) {
                console_cancel_hold.update(true, SDL_GetTicks());
                continue;
            }
            if (console_capture && (capture_key >= 0 || capture_pad >= 0) &&
                e.type == SDL_EVENT_KEY_UP && e.key.key == SDLK_ESCAPE) {
                console_cancel_hold.update(false, SDL_GetTicks());
                continue;
            }
            if (capture_key >= 0 && e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                if (e.key.key == SDLK_ESCAPE && !console_capture) capture_key = -1;
                else if (e.key.key == SDLK_ESCAPE) {}
                else bind_key(e.key.key == SDLK_BACKSPACE || e.key.key == SDLK_DELETE ? SDLK_UNKNOWN : e.key.key);
                continue;
            }
            if (capture_pad >= 0) {
                if (e.type == SDL_EVENT_KEY_DOWN && (e.key.key == SDLK_ESCAPE || e.key.key == SDLK_BACKSPACE || e.key.key == SDLK_DELETE)) {
                    if (e.key.key == SDLK_ESCAPE && !console_capture) capture_pad = -1;
                    else if (e.key.key == SDLK_ESCAPE) {}
                    else bind_pad({});
                    continue;
                }
                if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                    const bool back = (console_controller_family == kq9e::console_ui::ControllerFamily::Nintendo)
                        ? e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH
                        : e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST;
                    if (console_capture && back) {
                        console_cancel_candidate = {kq9e::PadInput::Button, e.gbutton.button};
                        console_cancel_hold.update(true, SDL_GetTicks());
                        continue;
                    }
                    bind_pad({kq9e::PadInput::Button, e.gbutton.button});
                    continue;
                }
                if (console_capture && e.type == SDL_EVENT_GAMEPAD_BUTTON_UP &&
                    console_cancel_candidate.kind == kq9e::PadInput::Button &&
                    console_cancel_candidate.index == e.gbutton.button) {
                    console_cancel_hold.update(false, SDL_GetTicks());
                    bind_pad(console_cancel_candidate);
                    console_cancel_candidate = {};
                    continue;
                }
                if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e.gaxis.value > 24000 &&
                    (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) {
                    bind_pad({kq9e::PadInput::Trigger, e.gaxis.axis});
                    continue;
                }
                if (e.type == SDL_EVENT_GAMEPAD_BUTTON_UP || e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) continue;
            }
            if(e.type==SDL_EVENT_KEY_DOWN&&!e.key.repeat) console_input_source=kq9e::console_ui::InputSource::Keyboard;
            else if(e.type==SDL_EVENT_MOUSE_MOTION||e.type==SDL_EVENT_MOUSE_BUTTON_DOWN||e.type==SDL_EVENT_MOUSE_WHEEL)
                console_input_source=kq9e::console_ui::InputSource::Mouse;
            else if(e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
                    (e.type==SDL_EVENT_GAMEPAD_AXIS_MOTION&&std::abs(int(e.gaxis.value))>10000)) {
                console_input_source=kq9e::console_ui::InputSource::Gamepad;
                const SDL_JoystickID id=e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN?e.gbutton.which:e.gaxis.which;
                for(SDL_Gamepad* pad:pads) if(SDL_GetGamepadID(pad)==id) {
                    console_controller_family=kq9e::console_ui::classify_controller(
                        console_controller_kind(SDL_GetGamepadType(pad)));
                    break;
                }
            }
            const Uint64 event_now = SDL_GetTicks();
            if (console_input_source != last_logged_console_source &&
                event_now - last_console_source_log >= 1000) {
                const char* source = console_input_source == kq9e::console_ui::InputSource::Keyboard ? "Keyboard" :
                    console_input_source == kq9e::console_ui::InputSource::Mouse ? "Mouse" : "Gamepad";
                log(std::string("console input source: ") + source);
                last_logged_console_source = console_input_source;
                last_console_source_log = event_now;
            }
            const bool text_editing = console_prefs_edit != CPE_None || console_text_input ||
                console_online_dialog.field_active || console_online_dialog.chat_editing ||
                ImGui::GetIO().WantTextInput;
            if (!text_editing && e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && !first_key_logged) {
                log(std::string("input: first key: ") + safe_key_name(e.key.key));
                first_key_logged = true;
            } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !first_mouse_logged) {
                log("input: first mouse click");
                first_mouse_logged = true;
            } else log_first_gamepad_input(e);
            ImGui_ImplSDL3_ProcessEvent(&e);
            switch (e.type) {
            case SDL_EVENT_QUIT: quit = true; break;
            case SDL_EVENT_KEY_DOWN:
                if (e.key.repeat) break;
                if (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT))) {
                    settings.fullscreen = !settings.fullscreen;
                    menu_forced = false;
                    settings_changed();
                } else if (e.key.key == SDLK_F2) {
                    cycle_layout();
                } else if (e.key.key == SDLK_F1) {
                    show_prefs = !show_prefs;
                } else if (e.key.key == SDLK_ESCAPE) {
                    if (console_home) break;
                    if (confirm != Confirm::None) confirm = Confirm::None;
                    else if (show_prefs || show_about || show_mods) show_prefs = show_about = show_mods = false;
                    else if (settings.fullscreen) menu_forced = !menu_forced;
                }
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                log("window focus lost");
                touching = false;
                pad_finger = -1;
                break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED: log("window focus gained"); break;
            case SDL_EVENT_WINDOW_MINIMIZED:
                window_minimized.store(true, std::memory_order_relaxed);
                log("window minimized");
                break;
            case SDL_EVENT_WINDOW_RESTORED:
                window_minimized.store(false, std::memory_order_relaxed);
                log("window restored");
                break;
            case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
                if (!touchpad_logged) {
                    touchpad_logged = true;
                    log("touchpad input received");
                }
                if (pad_finger < 0) {
                    pad_finger = e.gtouchpad.finger;
                    pad_x = e.gtouchpad.x;
                    pad_y = e.gtouchpad.y;
                    cursor_until = SDL_GetTicksNS() + kCursorShowNs;
                }
                break;
            case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
                if (e.gtouchpad.finger == pad_finger) {
                    // The pad is about twice as wide as it is tall, so equal finger travel moves the cursor equally.
                    cur_x = std::clamp(cur_x + (e.gtouchpad.x - pad_x) * kPadSpeed, 0.f, 255.f);
                    cur_y = std::clamp(cur_y + (e.gtouchpad.y - pad_y) * kPadSpeed * 0.5f, 0.f, 191.f);
                    pad_x = e.gtouchpad.x;
                    pad_y = e.gtouchpad.y;
                    cursor_until = SDL_GetTicksNS() + kCursorShowNs;
                }
                break;
            case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
                if (e.gtouchpad.finger == pad_finger) pad_finger = -1;
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
                add_gamepad(e.gdevice.which);
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                pads.erase(std::remove_if(pads.begin(), pads.end(), [&](SDL_Gamepad* p) {
                               if (SDL_GetGamepadID(p) != e.gdevice.which) return false;
                               log_pad(p, "controller removed");
                               SDL_CloseGamepad(p);
                               return true;
                           }),
                           pads.end());
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (e.button.button == SDL_BUTTON_LEFT && !ImGui::GetIO().WantCaptureMouse) touching = true;
                break;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (e.button.button == SDL_BUTTON_LEFT) touching = false;
                break;
            case SDL_EVENT_WINDOW_RESIZED:
                if (!settings.fullscreen) {
                    size_dirty = true;
                    size_changed_at = SDL_GetTicks();
                }
                break;
            case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
                refresh_display_scale();
                break;
            case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
                if (settings.fullscreen) {
                    settings.fullscreen = false;
                    settings_changed();
                }
                break;
            default: break;
            }
        }
    }

    // ---- UI ----

    void draw_menu_bar() {
        menu_height_px = 0;
        if (!menu_visible()) return;
        if (!ImGui::BeginMainMenuBar()) return;
        if (ImGui::BeginMenu(kq9e::tr("File"))) {
            const bool have_save = fs::exists(save_path);
            if (ImGui::MenuItem(kq9e::tr("Export save..."), nullptr, false, have_save && game_started)) start_export_dialog();
            if (ImGui::MenuItem(kq9e::tr("Import save..."), nullptr, false, game_started)) start_import_dialog();
            if (ImGui::MenuItem(kq9e::tr("Delete save..."), nullptr, false, have_save && game_started)) confirm = Confirm::Delete;
            if (ImGui::MenuItem(kq9e::tr("Open saves folder"))) {
                std::error_code ec;
                fs::create_directories(save_path.parent_path(), ec);
                SDL_OpenURL(("file:///" + save_path.parent_path().generic_string()).c_str());
            }
            ImGui::Separator();
            if (ImGui::MenuItem(kq9e::tr("Restart game"), nullptr, false, game_started)) confirm = Confirm::Restart;
            if (ImGui::MenuItem(kq9e::tr("Exit"))) quit = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(kq9e::tr("Multiplayer"))) {
            online.menu_items();
            ImGui::EndMenu();
        }
        // [MODS] Mods menu for inspecting active hash, toggling mods, or opening mods/.
        if (ImGui::BeginMenu(kq9e::tr("Mods"))) {
            if (ImGui::MenuItem(kq9e::tr("Manage mods..."), nullptr, false, game_started)) {
                mod_ui_set = kq9e::mods::scan_mods(mods_dir, true);
                show_mods = true;
            }
            if (ImGui::MenuItem(kq9e::tr("Open mods folder"))) {
                std::error_code ec;
                const fs::path dir = mods_dir.empty() ? (data_dir / "mods") : mods_dir;
                fs::create_directories(dir, ec);
                SDL_OpenURL(("file:///" + dir.generic_string()).c_str());
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(kq9e::tr("Preferences"))) {
            if (ImGui::MenuItem(kq9e::tr("Settings..."), "F1")) show_prefs = true;
            ImGui::Separator();
            if (ImGui::BeginMenu(kq9e::tr("Screen layout"))) {
                for (int i = 0; i < kq9e::kLayoutCount; i++)
                    if (ImGui::MenuItem(kq9e::layout_name(kq9e::Layout(i)), i == 0 ? "F2 cycles" : nullptr, int(settings.layout) == i))
                        set_layout(kq9e::Layout(i));
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem(kq9e::tr("Swap screens"), swap_hint().c_str())) swap_screens();
            if (ImGui::MenuItem(kq9e::tr("Fullscreen"), "F11", &settings.fullscreen)) settings_changed();
            if (ImGui::MenuItem(kq9e::tr("Mute"), nullptr, &settings.mute)) settings_changed();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(kq9e::tr("Help"))) {
            if (ImGui::MenuItem(kq9e::tr("Controls and hotkeys"))) {
                show_prefs = true;
                open_tab = TabControls;
            }
            if (ImGui::MenuItem(kq9e::tr("About"))) show_about = true;
            ImGui::EndMenu();
        }
        if (update_result.state == kq9e::UpdateState::Available) {
            char _ul[256]; std::snprintf(_ul, sizeof _ul, kq9e::tr("Update: %s"), update_result.latest_tag.c_str());
            const std::string label = _ul;
            const float width = ImGui::CalcTextSize(label.c_str()).x;
            ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - width - 12.f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, .82f, .42f, 1.f));
            if (ImGui::Selectable(label.c_str(), false, 0, ImVec2(width, 0)))
                SDL_OpenURL(update_result.html_url.c_str());
            ImGui::PopStyleColor();
        }
        menu_height_px = ImGui::GetWindowSize().y * px_per_point();
        ImGui::EndMainMenuBar();
    }

    float px_per_point() const {
        int ww, wh, ow, oh;
        SDL_GetWindowSize(window, &ww, &wh);
        SDL_GetRenderOutputSize(renderer, &ow, &oh);
        return ww > 0 ? float(ow) / float(ww) : 1.f;
    }

    void center_next(float w, float h) {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
                                       vp->WorkPos.y + vp->WorkSize.y * 0.5f),
                                ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(std::max(1.f, std::min(w, vp->WorkSize.x - 16.f)),
                                       std::max(1.f, std::min(h, vp->WorkSize.y - 16.f))),
                                 ImGuiCond_Appearing);
    }

    ImGuiTabItemFlags tab_flags(int tab) const { return open_tab == tab ? ImGuiTabItemFlags_SetSelected : 0; }

    void draw_prefs() {
        if (!show_prefs) {
            capture_key = capture_pad = -1;
            return;
        }
        const float em = ImGui::GetFontSize();
        const float ui = em / 13.f;
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        const bool ui_shot = (std::getenv("KQ9E_UI_SHOT") != nullptr);
        if (ui_shot)
            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
                                           vp->WorkPos.y + (vp->WorkSize.x < 700.f * kq9e::ui_scale() ? 24.f : 80.f)),
                                    ImGuiCond_Appearing, ImVec2(0.5f, 0.f));
        else
            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
                                           vp->WorkPos.y + vp->WorkSize.y * 0.5f),
                                    ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        float pref_w = std::min(640.f * kq9e::ui_scale(), std::max(1.f, vp->WorkSize.x - 16.f));
        float pref_h = std::min((vp->WorkSize.x < 700.f * kq9e::ui_scale() ? 720.f : 560.f) * kq9e::ui_scale(),
                                std::max(1.f, vp->WorkSize.y - 16.f));
        if (!kq9e::begin_themed_window("##prefs", kq9e::tr("PREFERENCES"), &show_prefs, ImVec2(pref_w, pref_h),
                                       ImGuiWindowFlags_NoResize,
                                       nullptr, ImGuiCond_Always)) {
            return;
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        g_debug_items.clear();
        g_debug_content_valid = false;
        auto record_item = [&](const char* name) {
            if (!std::getenv("KQ9E_UI_SHOT")) return;
            g_debug_items.emplace_back(name, DebugRect{ImGui::GetItemRectMin(), ImGui::GetItemRectMax()});
        };
        auto record_text = [&](const char* name) { record_item(name); };
        static int selected_tab = TabVideo;
        if (open_tab != TabNone) { selected_tab = open_tab; open_tab = TabNone; }

        const char* tab_names[4] = {kq9e::tr("Video"), kq9e::tr("Audio"), kq9e::tr("Controls"), kq9e::tr("General")};
        ImU32 tab_gems[4] = {IM_COL32(0x38,0xA8,0x56,255), IM_COL32(0xCF,0x44,0x3C,255), IM_COL32(0x3C,0x78,0xD0,255), IM_COL32(0x8C,0x52,0xC4,255)};
        ImFont* tab_font = kq9e::font_heading();
        float tab_text_size = tab_font->FontSize;
        float tab_h = std::max(em * 1.85f, 34.f * ui);
        const float gem_gap = 7.f * kq9e::ui_scale();
        float tab_row_width = 0.f;
        for (int i = 0; i < 4; ++i)
            tab_row_width += tab_font->CalcTextSizeA(tab_text_size, FLT_MAX, 0.f, tab_names[i]).x +
                             32.f * ui + em * 0.56f + gem_gap + (i ? 4.f * ui : 0.f);
        if (tab_row_width > ImGui::GetContentRegionAvail().x) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##preferences-tab", tab_names[selected_tab])) {
                for (int i = 0; i < 4; ++i)
                    if (ImGui::Selectable(tab_names[i], selected_tab == i)) selected_tab = i;
                ImGui::EndCombo();
            }
        } else for (int i = 0; i < 4; i++) {
            ImGui::PushID(100 + i);
            float label_w = tab_font->CalcTextSizeA(tab_text_size, FLT_MAX, 0.0f, tab_names[i]).x;
            float pad = 16.f * ui;
            float tab_w = label_w + pad * 2.f + em * 0.56f + gem_gap;
            if (ImGui::InvisibleButton("##tab", ImVec2(tab_w, tab_h))) selected_tab = i;
            ImVec2 tmin = ImGui::GetItemRectMin();
            ImVec2 tmax = ImGui::GetItemRectMax();
            bool active = selected_tab == i;
            ImU32 fill = active ? IM_COL32(0x22,0x2A,0x3A,255) : IM_COL32(0x17,0x1C,0x26,255);
            ImU32 border = active ? IM_COL32(0xB8,0x96,0x44,255) : IM_COL32(0x4A,0x41,0x2A,255);
            dl->AddRectFilled(tmin, tmax, fill);
            dl->AddRect(tmin, tmax, border, 0.f, 0, 1.f * ui);
            if (active) dl->AddLine(tmin, ImVec2(tmax.x, tmin.y), IM_COL32(0xE0,0xC0,0x68,255), 2.f * ui);
            const float gem_cx = tmin.x + pad + em * 0.28f;
            kq9e::draw_gem(dl, ImVec2(gem_cx, (tmin.y + tmax.y) * 0.5f), em * 0.28f, tab_gems[i]);
            const float label_left = gem_cx + em * 0.28f + gem_gap;
            dl->AddText(tab_font, tab_text_size, ImVec2(label_left, tmin.y + (tab_h - tab_text_size) * 0.5f), active ? IM_COL32(0xE2,0xC1,0x63,255) : IM_COL32(0x93,0x8D,0x7A,255), tab_names[i]);
            ImGui::SameLine(0.f, 4.f * ui);
            ImGui::PopID();
        }
        ImGui::NewLine();
        float rule_y = ImGui::GetCursorScreenPos().y;
        float content_left = ImGui::GetCursorScreenPos().x;
        float content_right = content_left + ImGui::GetContentRegionAvail().x;
        float x0 = content_left;
        float x1 = content_right;
        dl->AddLine(ImVec2(x0, rule_y), ImVec2(x1, rule_y), IM_COL32(0xB8,0x96,0x44,255), 1.f * ui);
        ImGui::Dummy(ImVec2(0.f, 4.f * ui));

        bool changed = false;
        if (ImGui::BeginChild("##prefs_scroll", ImVec2(0, 0), ImGuiChildFlags_None)) {
            if (const char* sc = std::getenv("KQ9E_UI_SCENE"))
                if (std::string(sc).find("short") != std::string::npos) {
                    static int _frame = 0;
                    _frame++;
                    if (_frame >= 5 && _frame <= 6) ImGui::SetScrollY(ImGui::GetScrollMaxY() * 0.5f);
                }
            if (selected_tab == TabVideo) {
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.f * ui, 8.f * ui));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f * ui, 6.f * ui));
                if (ImGui::BeginChild("##sl", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                    ImDrawList* cdl = ImGui::GetWindowDrawList();
                    kq9e::heading_small_caps(kq9e::tr("Screen Layout"));
                    if (ImGui::BeginTable("layouts", 2, ImGuiTableFlags_SizingStretchSame)) {
                        ImGui::TableSetupColumn("##c0", ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn("##c1", ImGuiTableColumnFlags_WidthStretch);
                        const char* labels[4] = {kq9e::tr("Stacked"), kq9e::tr("Side by side"),
                                                 kq9e::tr("Single screen"), kq9e::tr("Large + small")};
                        for (int i = 0; i < 4; i++) {
                            ImGui::TableNextColumn();
                            ImGui::PushID(200 + i);
                            float card_w = ImGui::GetContentRegionAvail().x;
                            float card_h = em * 2.6f;
                            if (ImGui::InvisibleButton("##card", ImVec2(card_w, card_h))) set_layout(kq9e::Layout(i));
                            if (i == 2 && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kq9e::tr("Single screen (focused only)"));
                            ImVec2 cmin = ImGui::GetItemRectMin();
                            ImVec2 cmax = ImGui::GetItemRectMax();
                            bool sel = settings.layout == static_cast<kq9e::Layout>(i);
                            ImU32 cfill = sel ? IM_COL32(0x1B, 0x22, 0x31, 255) : IM_COL32(0x12, 0x16, 0x1F, 255);
                            ImU32 cborder = sel ? IM_COL32(0xB8, 0x96, 0x44, 255) : IM_COL32(0x4A, 0x41, 0x2A, 255);
                            cdl->AddRectFilled(cmin, cmax, cfill);
                            cdl->AddRect(cmin, cmax, cborder, 0.f, 0, 1.f * ui);
                            float box_size = 15.f * ui;
                            float box_x = cmin.x + 8.f * ui;
                            float box_y = cmin.y + (card_h - box_size) * 0.5f;
                            cdl->AddRect(ImVec2(box_x, box_y), ImVec2(box_x + box_size, box_y + box_size), IM_COL32(0xB8, 0x96, 0x44, 255), 0.f, 0, 1.f * ui);
                            if (sel) kq9e::draw_gem(cdl, ImVec2(box_x + box_size * 0.5f, box_y + box_size * 0.5f), box_size * 0.28f, IM_COL32(0xD4, 0xAF, 0x48, 255));
                            {
                                const char* lab = labels[i];
                                float avail = cmax.x - (box_x + box_size + 8.f * ui) - 8.f * ui;
                                std::string _t = lab;
                                if (ImGui::CalcTextSize(_t.c_str()).x > avail) {
                                    while (!_t.empty() && ImGui::CalcTextSize((_t + "...").c_str()).x > avail) _t.pop_back();
                                    _t += "...";
                                }
                                cdl->AddText(kq9e::font_body(), em, ImVec2(box_x + box_size + 8.f * ui, cmin.y + (card_h - em) * 0.5f), IM_COL32(0xEC, 0xE6, 0xD3, 255), _t.c_str());
                            }
                            auto draw_layout_mini = [&](ImDrawList* dl2, ImVec2 p, int kind) {
                                const ImU32 green = IM_COL32(0x38, 0xA8, 0x56, 255);
                                const ImU32 slate = IM_COL32(0x3B, 0x4B, 0x63, 255);
                                float x = p.x + 2.f * ui, y = p.y + 1.f * ui;
                                switch (kind) {
                                    case 0:
                                        dl2->AddRectFilled(ImVec2(x + 2 * ui, y), ImVec2(x + 14 * ui, y + 8 * ui), green);
                                        dl2->AddRectFilled(ImVec2(x + 2 * ui, y + 10 * ui), ImVec2(x + 14 * ui, y + 18 * ui), slate);
                                        break;
                                    case 1:
                                        dl2->AddRectFilled(ImVec2(x, y + 1 * ui), ImVec2(x + 12 * ui, y + 10 * ui), green);
                                        dl2->AddRectFilled(ImVec2(x + 14 * ui, y + 1 * ui), ImVec2(x + 26 * ui, y + 10 * ui), slate);
                                        break;
                                    case 2:
                                        dl2->AddRectFilled(ImVec2(x + 4 * ui, y + 2 * ui), ImVec2(x + 22 * ui, y + 15 * ui), green);
                                        break;
                                    case 3:
                                        dl2->AddRectFilled(ImVec2(x, y), ImVec2(x + 18 * ui, y + 14 * ui), green);
                                        dl2->AddRectFilled(ImVec2(x + 19 * ui, y + 8 * ui), ImVec2(x + 27 * ui, y + 14 * ui), slate);
                                        break;
                                    default: break;
                                }
                            };
                            draw_layout_mini(cdl, ImVec2(cmax.x - 34.f * ui, cmin.y + (card_h - 20.f * ui) * 0.5f), i);
                            ImGui::PopID();
                        }
                        ImGui::EndTable();
                    }
                    if (ImGui::Checkbox(kq9e::tr("Bottom screen first / focused"), &settings.swap_screens)) changed = true;
                    record_item("Bottom screen first / focused");
                    ImGui::SameLine();
                    ImGui::TextDisabled("(%s)", swap_hint().c_str());
                    record_item("Swap hint");
                    float slider_group_w = em * 10.f + ImGui::CalcTextSize("Gap between screens").x + em * 0.8f;
                    float target_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - slider_group_w;
                    if (ImGui::GetContentRegionAvail().x >= 600.f * ui &&
                        target_x > ImGui::GetCursorPosX() + em) {
                        ImGui::SameLine();
                        ImGui::SetCursorPosX(target_x);
                    } else {
                        const float next_y = ImGui::GetItemRectMax().y + ImGui::GetStyle().ItemSpacing.y;
                        ImGui::SetCursorScreenPos(ImVec2(ImGui::GetWindowPos().x + ImGui::GetStyle().WindowPadding.x, next_y));
                        float t2 = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - slider_group_w;
                        if (t2 > ImGui::GetCursorPosX() + em) { ImGui::SetCursorPosX(t2); }
                    }
                    ImGui::TextUnformatted(kq9e::tr("Gap between screens"));
                    record_item("Gap label");
                    ImGui::SameLine(0.f, em * 0.8f);
                    ImGui::SetNextItemWidth(em * 10);
                    ImGui::PushFont(kq9e::font_mono());
                    changed |= ImGui::SliderInt("##gap", &settings.screen_gap, 0, 96, "%d px", ImGuiSliderFlags_AlwaysClamp);
                    record_item("Gap slider");
                    ImGui::PopFont();
                }
                ImGui::EndChild();
                ImGui::PopStyleVar(2);
                ImGui::Dummy(ImVec2(0, 10.f * ui));

                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.f * ui, 8.f * ui));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f * ui, 6.f * ui));
                if (ImGui::BeginChild("##ws", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                    kq9e::heading_small_caps(kq9e::tr("Window & Scaling"));
                    changed |= ImGui::Checkbox(kq9e::tr("Fullscreen (F11)"), &settings.fullscreen);
                    float _fs_w = ImGui::CalcTextSize("Fullscreen (F11)").x + ImGui::GetStyle().FramePadding.x * 2.f + 28.f * ui +
                                  ImGui::CalcTextSize("Whole-number scaling only (sharpest)").x + ImGui::GetStyle().FramePadding.x * 2.f;
                    if (_fs_w <= ImGui::GetContentRegionAvail().x + ImGui::CalcTextSize("Fullscreen (F11)").x) {
                        ImGui::SameLine(0, 28.f * ui);
                    } else {
                        ImGui::NewLine();
                    }
                    changed |= ImGui::Checkbox(kq9e::tr("Whole-number scaling only (sharpest)"), &settings.integer_scale);
#ifndef __PROSPERO__
                    static const std::array<const char*, 6> renderer_ids{
                        "auto", "vulkan", "direct3d12", "direct3d11", "opengl", "software"};
                    static const std::array<const char*, 6> renderer_labels{
                        "Auto", "Vulkan", "Direct3D 12", "Direct3D 11", "OpenGL", "Software"};
                    std::vector<int> renderer_choices{0, 1, 4, 5};
#if defined(_WIN32)
                    renderer_choices = {0, 1, 2, 3, 4, 5};
#endif
                    int current_renderer = 0;
                    for (int i = 0; i < int(renderer_ids.size()); ++i)
                        if (settings.renderer == renderer_ids[size_t(i)]) current_renderer = i;
                    if (ImGui::BeginCombo(kq9e::tr("Renderer"), kq9e::tr(renderer_labels[size_t(current_renderer)]))) {
                        for (int i : renderer_choices) if (ImGui::Selectable(
                                kq9e::tr(renderer_labels[size_t(i)]), i == current_renderer)) {
                            settings.renderer = renderer_ids[size_t(i)];
                            changed = true;
                        }
                        ImGui::EndCombo();
                    }
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", kq9e::tr("Renderer changes take effect next start. Filters require Vulkan (or Auto)."));
                    changed |= ImGui::Checkbox(kq9e::tr("Prefer power-saving GPU"), &settings.gpu_low_power);
                    ImGui::PushTextWrapPos(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x);
                    ImGui::TextDisabled("%s", kq9e::tr("Uses the integrated GPU on laptops with two GPUs (Vulkan / Direct3D 12). Windows Settings > Display > Graphics can also choose the GPU per app. Filters require Vulkan (or Auto). Takes effect next start."));
                    ImGui::PopTextWrapPos();
#endif
                }
                ImGui::EndChild();
                ImGui::PopStyleVar(2);
                ImGui::Dummy(ImVec2(0, 10.f * ui));

                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.f * ui, 8.f * ui));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f * ui, 6.f * ui));
                if (ImGui::BeginChild("##sf", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                    kq9e::heading_small_caps(kq9e::tr("Screen Filter & Handheld Shaders"));
                    if (filters.available()) {
                        int f = settings.filter;
                        float filter_w = ImGui::CalcTextSize(kq9e::filter_name(kq9e::ScreenFilter(f))).x + em * 4.f;
                        ImGui::SetNextItemWidth(std::max(em * 10.f, filter_w));
                        if (ImGui::BeginCombo("##filter", kq9e::filter_name(kq9e::ScreenFilter(f)))) {
                            for (int i = 0; i < int(kq9e::ScreenFilter::Count); i++)
                                if (ImGui::Selectable(kq9e::filter_name(kq9e::ScreenFilter(i)), i == f)) {
                                    settings.filter = i;
                                    changed = true;
                                }
                            ImGui::EndCombo();
                        }
                        ImGui::SameLine(0, 8.f * ui);
                        ImGui::TextUnformatted(kq9e::tr("Filter"));
                        if (settings.filter != int(kq9e::ScreenFilter::None) && settings.filter != int(kq9e::ScreenFilter::Sharp)) {
                            float strength_group_w = em * 10.f + ImGui::CalcTextSize("Filter strength").x + em * 0.8f;
                            float strength_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - strength_group_w;
                            if (strength_x > ImGui::GetCursorPosX() + em) {
                                ImGui::SameLine();
                                ImGui::SetCursorPosX(strength_x);
                            } else {
                                ImGui::SameLine(0, 16.f * ui);
                            }
                            ImGui::SetNextItemWidth(em * 10);
                            ImGui::PushFont(kq9e::font_mono());
                            changed |= ImGui::SliderInt("##strength", &settings.filter_strength, 0, 100, "%d%%",
                                                        ImGuiSliderFlags_AlwaysClamp);
                            ImGui::PopFont();
                            ImGui::SameLine(0, 8.f * ui);
                            ImGui::TextUnformatted(kq9e::tr("Filter strength"));
                        }
                        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                        ImGui::TextWrapped("%s", kq9e::filter_help(kq9e::ScreenFilter(settings.filter)));
                        ImGui::PopStyleColor();
                        ImGui::Separator();
                        if (true) {
                            if (ImGui::Checkbox(kq9e::tr("Smooth pixels (filtered)"), &settings.smooth)) changed = true;
                            record_item("Smooth pixels checkbox");
                            const char* smooth_help = kq9e::tr("Applies plain linear texture filtering when Filter is set to None.");
                            float help_w = ImGui::CalcTextSize(smooth_help).x;
                            float help_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - help_w;
                            if (ImGui::GetContentRegionAvail().x >= help_w + ImGui::CalcTextSize("Smooth pixels (filtered)").x + 48.f * ui &&
                                help_x > ImGui::GetCursorPosX() + em) {
                                ImGui::SameLine();
                                ImGui::SetCursorPosX(help_x);
                            } else {
                                const float next_y = ImGui::GetItemRectMax().y + ImGui::GetStyle().ItemSpacing.y;
                                ImGui::SetCursorScreenPos(ImVec2(ImGui::GetWindowPos().x + ImGui::GetStyle().WindowPadding.x, next_y));
                            }
                            ImGui::PushTextWrapPos(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x);
                            ImGui::TextWrapped("%s", smooth_help);
                            ImGui::PopTextWrapPos();
                            record_item("Smooth pixels helper");
                        }
                    } else {
                        ImGui::TextDisabled("%s", kq9e::tr("Screen filters need a Vulkan graphics driver (not found)."));
                        if (!filters.available() || settings.filter == 0)
                            changed |= ImGui::Checkbox(kq9e::tr("Smooth pixels (filtered)"), &settings.smooth);
                    }
                }
                ImGui::EndChild();
                ImGui::PopStyleVar(2);
            } else if (selected_tab == TabAudio) {
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.f * ui, 8.f * ui));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f * ui, 6.f * ui));
                if (ImGui::BeginChild("##audio", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                    kq9e::heading_small_caps(kq9e::tr("Master Output"));
                    if (ImGui::BeginTable("audio_gains", 2, ImGuiTableFlags_SizingFixedFit)) {
                        ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed, em * 11.5f);
                        ImGui::TableSetupColumn("Gain", ImGuiTableColumnFlags_WidthStretch);
                        const auto gain_row = [&](const char* label, const char* id, int& value) {
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            ImGui::AlignTextToFramePadding();
                            ImGui::TextUnformatted(label);
                            record_item(label);
                            ImGui::TableSetColumnIndex(1);
                            ImGui::PushFont(kq9e::font_mono());
                            ImGui::SetNextItemWidth(-FLT_MIN);
                            changed |= ImGui::SliderInt(id, &value, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
                            ImGui::PopFont();
                            record_item(id);
                        };
                        gain_row("Volume", "##volume", settings.volume);
                        gain_row("Music", "##music", settings.music_volume);
                        gain_row("Sound effects", "##sfx", settings.sfx_volume);
                        gain_row("Low-health warning", "##low_health", settings.low_health_volume);
                        ImGui::EndTable();
                    }
                    ImGui::TextWrapped("%s", kq9e::tr("The repeating beep when your hearts are low."));
                    changed |= ImGui::Checkbox(kq9e::tr("Mute"), &settings.mute);
                    ImGui::Separator();
                    ImGui::TextWrapped("%s", kq9e::tr("Music includes fanfares and jingles. Master volume and mute apply to all audio."));
                }
                ImGui::EndChild();
                ImGui::PopStyleVar(2);
            } else if (selected_tab == TabControls) {
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.f * ui, 8.f * ui));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f * ui, 6.f * ui));
                if (ImGui::BeginChild("##ctrl", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                    draw_controls_page(changed);
                }
                ImGui::EndChild();
                ImGui::PopStyleVar(2);
            } else if (selected_tab == TabGeneral) {
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.f * ui, 8.f * ui));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f * ui, 6.f * ui));
                if (ImGui::BeginChild("##gen", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                    g_debug_content = {ImGui::GetWindowDrawList()->GetClipRectMin(),
                                       ImGui::GetWindowDrawList()->GetClipRectMax()};
                    g_debug_content_valid = true;
                    if (!netplay_name_loaded || netplay_name_loaded_value != settings.player_name) {
                        std::snprintf(netplay_name_buf.data(),netplay_name_buf.size(),"%s",settings.player_name.c_str());
                        netplay_name_loaded_value=settings.player_name;
                        netplay_name_loaded=true;
                    }
                    ImGui::TextUnformatted(kq9e::tr("Netplay name"));
                    record_item("Netplay name label");
                    ImGui::SetNextItemWidth(std::min(320.f*ui,ImGui::GetContentRegionAvail().x));
                    if (ImGui::InputTextWithHint("##netplay-name","Player",netplay_name_buf.data(),
                                                 netplay_name_buf.size())) {
                        settings.player_name=kq9e::truncate_utf8(netplay_name_buf.data(),16);
                        std::snprintf(netplay_name_buf.data(),netplay_name_buf.size(),"%s",settings.player_name.c_str());
                        netplay_name_loaded_value=settings.player_name;
                        kq9e::net::set_player_name(settings.player_name);
                        changed=true;
                    }
                    record_item("Netplay name field");
                    ImGui::Dummy(ImVec2(0,8.f*ui));
                    kq9e::heading_small_caps(kq9e::tr("Menu Behaviour"));
                    changed |= ImGui::Checkbox(kq9e::tr("Pause the game while menus are open"), &settings.pause_in_menus);
                    ImGui::PushTextWrapPos(0.f);
                    ImGui::TextDisabled("%s", kq9e::tr("While a window, dropdown or file dialog is open, the game waits (not online)."));
                    ImGui::PopTextWrapPos();
                    record_text("text: menu pause note");
                    if (ImGui::Checkbox(kq9e::tr("Console UI"), &settings.console_ui)) {
                        if (settings.console_ui && settings.layout == kq9e::Layout::Stacked) {
                            settings.layout = kq9e::Layout::Single;
                            settings.swap_screens = false;
                        }
                        console_home = settings.console_ui;
                        console_last_keys = 0;
                        console_flip_screen = false;
                        changed = true;
                    }
                    record_item("Console UI checkbox");
                    ImGui::PushTextWrapPos(0.f);
                    ImGui::TextDisabled("%s", kq9e::tr("Controller-first home screen and shortcuts: Play, Online, Preferences, Quit; default single screen; in game R3 Online, press L2+R2 switches screens, hold Start+Select returns here."));
                    ImGui::PopTextWrapPos();
                    record_text("text: console UI help");
                    ImGui::Dummy(ImVec2(0, 10.f * ui));
                    kq9e::heading_small_caps(kq9e::tr("Language"));
                    const auto languages = game_region ? kq9e::languages_for_region(*game_region)
                                                       : std::span<const kq9e::GameLanguage>(kq9e::kAllGameLanguages);
                    if (game_language_combo(settings.language, languages)) {
                        changed = true;
                        kq9e::set_ui_language(settings.language);
                    }
                    record_item("Language combo");
                    ImGui::TextDisabled("%s", kq9e::tr("Sets the game and interface language. Game text changes the next time the game starts."));
                    record_text("text: language restart note");
                    if (settings.language != boot_language) {
                        if (ImGui::Button(kq9e::tr("Restart now"))) confirm = Confirm::Restart;
                        record_item("Restart now button");
                    }
                    ImGui::Dummy(ImVec2(0, 10.f * ui));
                    kq9e::heading_small_caps(kq9e::tr("Online Play"));
                    {
                        if (ImGui::Checkbox(kq9e::tr("Allow direct connections"), &settings.direct)) {
                            kq9e::net::set_direct(settings.direct);
                            changed = true;
                        }
                        ImGui::PushTextWrapPos(0.f);
                        ImGui::TextDisabled("%s", kq9e::tr("Off: all game traffic goes through the relay, and other players never see your IP\naddress. On: your IP address (and your address on your home network) is shared\nwith the others in the room who also turned this on, and game data goes straight\nbetween you where your routers allow it: a little less lag, less load on the relay.\nOnly turn it on when playing with people you trust."));
                        ImGui::PopTextWrapPos();
                        record_text("text: direct connection help");
                    }
                    ImGui::Dummy(ImVec2(0, 10.f * ui));
                    kq9e::heading_small_caps(kq9e::tr("RetroAchievements"));
                    {
                        if (ImGui::Checkbox(kq9e::tr("Enable RetroAchievements"), &settings.ra_enabled)) changed = true;
                        ImGui::PushTextWrapPos(0.f);
                        ImGui::TextDisabled("%s", kq9e::tr("Takes effect next time you start the game."));
                        ImGui::PopTextWrapPos();
                        if (!settings.ra_enabled) {
                            ImGui::TextDisabled("%s", kq9e::tr("RetroAchievements are turned off."));
                        } else {
                            const bool signed_in = !kq9e::ra::user().empty();
                            if (!signed_in) {
                                if (ra_user_buf[0] == '\0' && !kq9e::ra::user().empty()) {}
                                ImGui::TextUnformatted(kq9e::tr("Username"));
                                ImGui::SetNextItemWidth(std::min(320.f*ui, ImGui::GetContentRegionAvail().x));
                                ImGui::InputText("##ra-user", ra_user_buf.data(), ra_user_buf.size());
                                ImGui::TextUnformatted(kq9e::tr("Password"));
                                ImGui::SetNextItemWidth(std::min(320.f*ui, ImGui::GetContentRegionAvail().x));
                                ImGui::InputText("##ra-pass", ra_pass_buf.data(), ra_pass_buf.size(), ImGuiInputTextFlags_Password);
                                bool can_signin = ra_user_buf[0] != '\0' && ra_pass_buf[0] != '\0'
                                    && kq9e::ra::enabled() && kq9e::ra::status() != kq9e::ra::StatusSigningIn;
                                if (!can_signin) ImGui::BeginDisabled();
                                if (ImGui::Button(kq9e::tr("Sign In"))) {
                                    ra_signin_error.clear();
                                    kq9e::ra::login(ra_user_buf.data(), ra_pass_buf.data());
                                    std::fill(ra_pass_buf.begin(), ra_pass_buf.end(), '\0');
                                }
                                if (!can_signin) ImGui::EndDisabled();
                                if (!ra_signin_error.empty()) {
                                    ImGui::TextColored(ImVec4(1.f,.4f,.4f,1.f), "%s", ra_signin_error.c_str());
                                }
                            } else {
                                ImGui::Text(kq9e::tr("Signed in as %s"), kq9e::ra::user().c_str());
                                if (ImGui::Button(kq9e::tr("Sign Out"))) { kq9e::ra::logout(); ra_list_dirty = true; ra_achievement_cache.clear(); }
                            }
                            std::string status;
                            int st = kq9e::ra::status();
                            if (st == kq9e::ra::StatusActive || st == kq9e::ra::StatusLoading) {
                                std::string gt = kq9e::ra::game_title();
                                if (!gt.empty()) ImGui::TextUnformatted(gt.c_str());
                                ImGui::TextDisabled("%s", kq9e::tr("Casual mode (softcore)"));
                            }
                            if (ImGui::Button(kq9e::tr("Achievements..."))) {
                                show_ra_achievements = true;
                            }
                        }
                        ImGui::TextDisabled("%s", kq9e::ra::credit());
                    }
                    ImGui::Separator();
                    ImGui::TextDisabled("%s", kq9e::tr("Settings are saved in settings.ini, beside the program by default."));
                }
                ImGui::EndChild();
                ImGui::PopStyleVar(2);
            }
                    ImGui::EndChild();
}


        open_tab = TabNone;
        if (changed) settings_changed();
        kq9e::end_themed_window();
    }
    void draw_controls_page(bool& changed) {
        const float em = ImGui::GetFontSize();
        ImGui::TextWrapped("%s", kq9e::tr("Click a binding, then press the key or gamepad button for it. Esc cancels, Backspace clears."));
        if (ImGui::BeginTable("binds", 3, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("Button", ImGuiTableColumnFlags_WidthFixed, em * 6.5f);
            ImGui::TableSetupColumn("Keyboard", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Gamepad", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (int b = 0; b < kSlots; b++) {
                ImGui::PushID(b);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                const char* btn_name = b == kSwapSlot ? "Swap screens" : kq9e::button_info(b).name;
                float name_avail = ImGui::GetContentRegionAvail().x;
                if (ImGui::CalcTextSize(btn_name).x > name_avail) {
                    std::string trunc = btn_name;
                    while (!trunc.empty() && ImGui::CalcTextSize((trunc + "...").c_str()).x > name_avail) trunc.pop_back();
                    trunc += "...";
                    ImGui::TextUnformatted(trunc.c_str());
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", btn_name);
                } else {
                    ImGui::TextUnformatted(btn_name);
                }
                ImGui::TableNextColumn();
                std::string key = capture_key == b ? "press a key..." : key_slot(b) == SDLK_UNKNOWN ? "(none)" : SDL_GetKeyName(key_slot(b));
                if (ImGui::Button((key + "##k").c_str(), ImVec2(-1, 0))) {
                    capture_key = b;
                    capture_pad = -1;
                }
                ImGui::TableNextColumn();
                std::string pad = capture_pad == b ? "press a button..." : kq9e::pad_input_label(pad_slot(b), pad_family());
                if (ImGui::Button((pad + "##p").c_str(), ImVec2(-1, 0))) {
                    capture_pad = b;
                    capture_key = -1;
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        changed |= ImGui::Checkbox(kq9e::tr("Left stick also moves"), &settings.stick_moves);
        if (ImGui::Button(kq9e::tr("Reset keyboard"))) {
            settings.reset_keys();
            changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(kq9e::tr("Reset gamepad"))) {
            settings.reset_pad();
            changed = true;
        }
        if (pads.empty()) { ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]); ImGui::TextWrapped("%s", kq9e::tr("No gamepad connected. Button names are shown by position.")); ImGui::PopStyleColor(); }
        for (SDL_Gamepad* p : pads) {
            const char* name = SDL_GetGamepadName(p);
            ImGui::TextDisabled("%s (%s layout)", name ? name : "Gamepad",
                                kq9e::pad_family_name(kq9e::pad_family(SDL_GetGamepadType(p))));
        }
        { ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]); ImGui::TextWrapped("%s", kq9e::tr("Touch screen: the mouse on the bottom screen, or a PS4/PS5 touchpad (slide to aim, press to touch).")); ImGui::PopStyleColor(); }
        kq9e::heading_small_caps(kq9e::tr("Hotkeys"));
        if (ImGui::BeginTable("hotkeys", 2)) {
            ImGui::TableSetupColumn("key", ImGuiTableColumnFlags_WidthFixed, em * 6);
            const std::string swap = swap_hint();
            const char* rows[][2] = {{"F1", kq9e::tr("Preferences")},
                                     {"F2", kq9e::tr("Next screen layout")},
                                     {swap.c_str(), kq9e::tr("Swap screens (change above)")},
                                     {"F11", kq9e::tr("Fullscreen (also Alt+Enter)")},
                                     {"Esc", kq9e::tr("Menu bar in fullscreen, close windows")}};
            for (auto& r : rows) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(r[0]);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(r[1]);
            }
            ImGui::EndTable();
        }
    }

    void draw_help() {
        if (show_about) {
            const float em = ImGui::GetFontSize();
            center_next(std::min(em * 36, 960.f), em * 14);
            if (ImGui::Begin(kq9e::tr("About"), &show_about, ImGuiWindowFlags_NoCollapse)) {
                g_debug_items.clear();
                const ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
                const ImVec2 pad = ImGui::GetStyle().WindowPadding;
                g_debug_content = {{pos.x + pad.x, pos.y + pad.y},
                                   {pos.x + size.x - pad.x, pos.y + size.y - pad.y}};
                g_debug_content_valid = true;
                ImGui::TextUnformatted(kTitle);
                if (std::getenv("KQ9E_UI_SHOT"))
                    g_debug_items.emplace_back("text:About title",
                                               DebugRect{ImGui::GetItemRectMin(), ImGui::GetItemRectMax()});
                ImGui::TextDisabled(kq9e::tr("Version %s"), KQ9E_VERSION_STRING);
                ImGui::Spacing();
                ImGui::TextWrapped("%s", kq9e::tr("A static recompilation of The Legend of Zelda: Four Swords Anniversary Edition (DSiWare), built on this PC from your own ROM. Not affiliated with Nintendo."));
                ImGui::Spacing();
                ImGui::TextWrapped("%s", kq9e::tr("Uses melonDS (GPLv3), FreeBIOS, SDL3 and Dear ImGui."));
                ImGui::Spacing();
                const char* url = "https://github.com/Shabbypenguin/FSAE-Recomp";
                if (ImGui::TextLink(url) && !SDL_OpenURL(url)) notify(std::string(kq9e::tr("Could not open project link: ")) + SDL_GetError());
                if (std::getenv("KQ9E_UI_SHOT"))
                    g_debug_items.emplace_back("text:Project link",
                                               DebugRect{ImGui::GetItemRectMin(), ImGui::GetItemRectMax()});
            }
            ImGui::End();
        }
    }

    // [MODS] In-app Mods manager window: displays active hash, mod list, enable/disable toggles, and folder button.
    void draw_mods() {
        if (!show_mods) return;
        const float em = ImGui::GetFontSize();
        center_next(em * 34, em * 24);
        if (!ImGui::Begin(kq9e::tr("Mods"), &show_mods, ImGuiWindowFlags_NoCollapse)) {
            ImGui::End();
            return;
        }
        ImGui::Text(kq9e::tr("Active: %s (hash %s)"), kq9e::net::local_mod_summary().c_str(),
                    kq9e::mods::format_hash(kq9e::net::local_mod_hash()).c_str());
        ImGui::SameLine();
        if (ImGui::Button(kq9e::tr("Rescan"))) mod_ui_set = kq9e::mods::scan_mods(mods_dir, true);
        ImGui::SameLine();
        if (ImGui::Button(kq9e::tr("Open folder"))) {
            std::error_code ec;
            fs::create_directories(mods_dir, ec);
            SDL_OpenURL(("file:///" + mods_dir.generic_string()).c_str());
        }
        if (mods_restart_needed) {
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f),
                               "%s", kq9e::tr("Mod selection changed. Restart the game for changes to take effect."));
            ImGui::SameLine();
            if (ImGui::SmallButton(kq9e::tr("Restart now"))) {
                confirm = Confirm::Restart;
                show_mods = false;
            }
        }
        ImGui::Separator();
        if (mod_ui_set.mods.empty()) {
            const std::string mods_display = kq9e::path_to_utf8(mods_dir);
            ImGui::TextDisabled(kq9e::tr("No mods found in %s"), mods_display.c_str());
            ImGui::TextWrapped("%s", kq9e::tr("Place mod folders inside mods/<mod_name>/rom/ or mods/<mod_name>/entries/."));
        } else if (ImGui::BeginTable("mods_tbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY,
                                     ImVec2(0, em * 15))) {
            ImGui::TableSetupColumn(kq9e::tr("On"), ImGuiTableColumnFlags_WidthFixed, em * 2.5f);
            ImGui::TableSetupColumn(kq9e::tr("Mod"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(kq9e::tr("Pri"), ImGuiTableColumnFlags_WidthFixed, em * 3.0f);
            ImGui::TableSetupColumn(kq9e::tr("Overrides"), ImGuiTableColumnFlags_WidthFixed, em * 5.5f);
            ImGui::TableHeadersRow();
            for (size_t i = 0; i < mod_ui_set.mods.size(); i++) {
                auto& m = mod_ui_set.mods[i];
                ImGui::PushID(int(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                bool on = m.enabled;
                if (ImGui::Checkbox("##on", &on)) {
                    if (kq9e::mods::set_mod_enabled(m, on)) mods_restart_needed = true;
                    else { char _b[256]; std::snprintf(_b, sizeof _b, kq9e::tr("Could not save the mod setting for %s."), m.name.c_str()); notify(_b); }
                }
                ImGui::TableNextColumn();
                std::string label = m.name;
                if (!m.version.empty()) label += " v" + m.version;
                if (!m.author.empty()) label += " (" + m.author + ")";
                ImGui::TextUnformatted(label.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%d", m.priority);
                ImGui::TableNextColumn();
                size_t entries_cnt = 0;
                for (const auto& [_, vec] : m.entry_files) entries_cnt += vec.size();
                ImGui::Text("%zu / %zu", m.nitro_files.size(), entries_cnt);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kq9e::tr("Whole NitroFS files / Stage C entry files"));
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::End();
    }

    void draw_confirm() {
        if (confirm == Confirm::None) return;
        const char* id = "Confirm##dlg";
        if (!ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(std::min(vp->Size.x - 16, ImGui::GetFontSize() * 26), FLT_MAX));
        if (ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
            const char* text = "";
            const char* ok = "OK";
            switch (confirm) {
            case Confirm::Import:
                text = "Replace your save with the chosen file? Your current save is backed up to saves/backups first. "
                       "The game restarts.";
                ok = "Import and restart";
                break;
            case Confirm::Delete:
                text = "Delete your save? It is backed up to saves/backups first. The game restarts with no save.";
                ok = "Delete and restart";
                break;
            case Confirm::Restart:
                text = "Restart the game? Progress since your last in-game save is lost.";
                ok = "Restart";
                break;
            default: break;
            }
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24);
            ImGui::TextUnformatted(text);
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            if (ImGui::Button(ok)) {
                const Confirm what = confirm;
                confirm = Confirm::None;
                ImGui::CloseCurrentPopup();
                do_confirmed(what);
            }
            ImGui::SameLine();
            if (ImGui::Button(kq9e::tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                confirm = Confirm::None;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }

    void process_ra_notices() {
        for (const auto& n : kq9e::ra::drain_notices()) {
            switch (n.kind) {
            case kq9e::ra::NoticeUnlock:
                notify(std::string("RetroAchievements: ") + n.title + " (" + std::to_string(n.points) + " points)");
                ra_list_dirty = true;
                break;
            case kq9e::ra::NoticeCompleted:
                notify(std::string("RetroAchievements: ") + n.title);
                ra_list_dirty = true;
                break;
            case kq9e::ra::NoticeGameReady:
                notify(std::string("RetroAchievements: ") + n.title + " - " + n.text);
                ra_list_dirty = true;
                break;
            case kq9e::ra::NoticeGameNotFound:
                notify(kq9e::tr("No achievement set for this copy of the game."));
                break;
            case kq9e::ra::NoticeSignedIn:
                notify(n.text);
                ra_signin_error.clear();
                ra_list_dirty = true;
                break;
            case kq9e::ra::NoticeSignInFailed:
                ra_signin_error = n.text;
                notify(std::string("RetroAchievements: ") + n.text);
                break;
            case kq9e::ra::NoticeSignInAgain:
                notify(kq9e::tr("Please sign in to RetroAchievements again."));
                break;
            case kq9e::ra::NoticeDisconnected:
            case kq9e::ra::NoticeReconnected:
            case kq9e::ra::NoticeServerError:
                notify(std::string("RetroAchievements: ") + n.text);
                break;
            default:
                break;
            }
        }
    }

    void draw_ra_achievements() {
        if (!show_ra_achievements) return;
        if (!ImGui::Begin(kq9e::tr("Achievements"), &show_ra_achievements, ImGuiWindowFlags_AlwaysAutoResize)) { ImGui::End(); return; }
        if (kq9e::ra::user().empty()) {
            ImGui::TextUnformatted(kq9e::tr("Sign in to see achievements."));
        } else {
            if (ImGui::Button(kq9e::tr("Refresh"))) ra_list_dirty = true;
            if (ra_list_dirty) {
                ra_achievement_cache = kq9e::ra::list();
                ra_list_dirty = false;
            }
            auto& list = ra_achievement_cache;
            if (list.empty()) {
                ImGui::TextUnformatted(kq9e::tr("No achievements for this copy of the game."));
            } else if (ImGui::BeginTable("ra_ach", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0, 300))) {
                ImGui::TableSetupColumn(kq9e::tr("Group"), ImGuiTableColumnFlags_WidthFixed, 110);
                ImGui::TableSetupColumn(kq9e::tr("Title"), ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn(kq9e::tr("Points"), ImGuiTableColumnFlags_WidthFixed, 60);
                ImGui::TableSetupColumn(kq9e::tr("Progress"), ImGuiTableColumnFlags_WidthFixed, 90);
                ImGui::TableHeadersRow();
                for (const auto& a : list) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(a.group.c_str());
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(a.title.c_str());
                    if (!a.description.empty()) {
                        ImGui::PushTextWrapPos();
                        ImGui::TextDisabled("%s", a.description.c_str());
                        ImGui::PopTextWrapPos();
                    }
                    ImGui::TableSetColumnIndex(2); ImGui::Text("%u", a.points);
                    ImGui::TableSetColumnIndex(3); ImGui::TextUnformatted(a.progress.c_str());
                }
                ImGui::EndTable();
            }
        }
        ImGui::End();
    }

    void draw_message() {
        message_toast_drawn = false;
        if (message.empty() || SDL_GetTicksNS() > message_until) return;
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y - 12), ImGuiCond_Always, ImVec2(0.5f, 1.f));
        ImGui::SetNextWindowBgAlpha(0.85f);
        ImGui::Begin("##msg", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::TextUnformatted(message.c_str());
        message_toast_pos = ImGui::GetWindowPos();
        message_toast_size = ImGui::GetWindowSize();
        message_toast_drawn = true;
        ImGui::End();
    }

    void draw_game_swap_hint() {
        game_hint_drawn = false;
        const Uint64 now = SDL_GetTicksNS();
        if (!game_hint_until || now >= game_hint_until || settings.layout != kq9e::Layout::Single ||
            ui_blocks_game()) return;
        const float remaining = float(game_hint_until - now) / 5'000'000'000.f;
        const float alpha = std::min(1.f, remaining * 4.f);
        std::string binding = settings.console_ui
            ? kq9e::console_ui::screen_swap_hint(
                  settings.swap_key == SDLK_UNKNOWN ? "" : SDL_GetKeyName(settings.swap_key))
            : swap_hint();
        std::string hint;
        if (!binding.empty()) hint = binding + ": ";
        hint += kq9e::tr(settings.console_ui ? "Switch screen" : "Swap screens");
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        const ImVec2 size = ImGui::CalcTextSize(hint.c_str());
        const float y = message_toast_drawn
            ? message_toast_pos.y - size.y - 12.f
            : ImGui::GetIO().DisplaySize.y - size.y - 36.f;
        const ImVec2 pos((ImGui::GetIO().DisplaySize.x - size.x) * 0.5f, y);
        game_hint_pos = pos;
        game_hint_size = size;
        game_hint_drawn = true;
        const ImU32 color = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, alpha));
        dl->AddText(ImVec2(pos.x + 1, pos.y + 1), IM_COL32(0, 0, 0, int(180 * alpha)), hint.c_str());
        dl->AddText(pos, color, hint.c_str());
    }

    void draw_save_warning() {
        if (!save_write_failed.load()) return;
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + 6.f),
                                ImGuiCond_Always, ImVec2(0.5f, 0.f));
        ImGui::SetNextWindowBgAlpha(0.92f);
        ImGui::Begin("##save-write-warning", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                                       ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing |
                                                       ImGuiWindowFlags_NoNav);
        ImGui::TextColored(ImVec4(1.f, .45f, .38f, 1.f), "%s", kq9e::tr("Save write failed — retrying; do not quit yet."));
        ImGui::End();
    }

#ifdef __PROSPERO__
    ImVec2 console_osk_size() {
        ImGuiIO& io = ImGui::GetIO();
        const float scale = std::max(0.25f, std::min(io.DisplaySize.x / 1280.f, io.DisplaySize.y / 800.f));
        float keyW = 70.f * scale;
        float keyH = 44.f * scale;
        float gap = 6.f * scale;
        ImGuiViewport* vp = ImGui::GetMainViewport();
        const ImGuiStyle& st = ImGui::GetStyle();
        const float padX = st.WindowPadding.x;
        const float padY = st.WindowPadding.y;
        auto content_size = [&]() {
            float tw = 10.f * keyW + 9.f * gap;
            float th = 4.f * keyH + 4.f * gap + keyH + gap + kq9e::console_ui::widget_line_height(scale) + 16.f * scale;
            return ImVec2(tw, th);
        };
        ImVec2 cs = content_size();
        float totalW = cs.x;
        float totalH = cs.y;
        const float maxW = vp->Size.x - 32.f * scale;
        const float maxH = vp->Size.y - 32.f * scale;
        if (totalW + 2.f * padX > maxW && totalW > 0.f) {
            const float f = maxW / (totalW + 2.f * padX);
            keyW *= f; keyH *= f; gap *= f;
            cs = content_size();
            totalW = cs.x;
            totalH = cs.y;
        }
        if (totalH + 2.f * padY > maxH && totalH > 0.f) {
            const float f = maxH / (totalH + 2.f * padY);
            keyW *= f; keyH *= f; gap *= f;
            cs = content_size();
            totalW = cs.x;
            totalH = cs.y;
        }
        return ImVec2(totalW + 2.f * padX, totalH + 2.f * padY);
    }

    void draw_console_osk() {
        ImGuiIO& io = ImGui::GetIO();
        const float scale = std::max(0.25f, std::min(io.DisplaySize.x / 1280.f, io.DisplaySize.y / 800.f));
        float keyW = 70.f * scale;
        float keyH = 44.f * scale;
        float gap = 6.f * scale;
        ImGuiViewport* vp = ImGui::GetMainViewport();
        const ImGuiStyle& st = ImGui::GetStyle();
        const float padX = st.WindowPadding.x;
        const float padY = st.WindowPadding.y;
        auto content_size = [&]() {
            float tw = 10.f * keyW + 9.f * gap;
            float th = 4.f * keyH + 4.f * gap + keyH + gap + kq9e::console_ui::widget_line_height(scale) + 16.f * scale;
            return ImVec2(tw, th);
        };
        ImVec2 cs = content_size();
        float totalW = cs.x;
        float totalH = cs.y;
        const float maxW = vp->Size.x - 32.f * scale;
        const float maxH = vp->Size.y - 32.f * scale;
        if (totalW + 2.f * padX > maxW && totalW > 0.f) {
            const float f = maxW / (totalW + 2.f * padX);
            keyW *= f; keyH *= f; gap *= f;
            cs = content_size();
            totalW = cs.x;
            totalH = cs.y;
        }
        if (totalH + 2.f * padY > maxH && totalH > 0.f) {
            const float f = maxH / (totalH + 2.f * padY);
            keyW *= f; keyH *= f; gap *= f;
            cs = content_size();
            totalW = cs.x;
            totalH = cs.y;
        }
        ImVec2 pos(vp->Pos.x + (vp->Size.x - (totalW + 2.f * padX)) * 0.5f,
                   vp->Pos.y + vp->Size.y - (totalH + 2.f * padY) - 16.f * scale);
        ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(totalW + 2.f * padX, totalH + 2.f * padY), ImGuiCond_Always);
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
            ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground;
        flags = (flags & ~ImGuiWindowFlags_NoBackground);
        ImGui::SetNextWindowBgAlpha(0.88f);
        ImGui::Begin("##console-osk", nullptr, flags);
        ImGui::SetWindowFontScale(kq9e::console_ui::widget_font_scale(scale));
        const ImVec4 normalBtn(0.12f, 0.14f, 0.18f, 0.95f);
        const ImVec4 selectedBtn(0.82f, 0.62f, 0.18f, 1.0f);
        const ImVec4 shiftOnBtn(0.55f, 0.42f, 0.12f, 0.95f);
        const ImVec4 normalTxt(0.92f, 0.92f, 0.92f, 1.0f);
        const ImVec4 selectedTxt(0.06f, 0.06f, 0.06f, 1.0f);
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < kConsoleOskRowLens[r]; c++) {
                char ch = kConsoleOskRows[r][c];
                char label[4] = { (console_osk_shift && ch >= 'a' && ch <= 'z') ? (char)(ch - 'a' + 'A') : ch, '\0', '\0', '\0' };
                bool sel = (console_osk_row == r && console_osk_col == c);
                ImVec4 btn = sel ? selectedBtn : normalBtn;
                ImVec4 txt = sel ? selectedTxt : normalTxt;
                ImGui::PushStyleColor(ImGuiCol_Button, btn);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, btn);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, btn);
                ImGui::PushStyleColor(ImGuiCol_Text, txt);
                ImGui::Button(label, ImVec2(keyW, keyH));
                ImGui::PopStyleColor(4);
                if (c < kConsoleOskRowLens[r] - 1) ImGui::SameLine(0.f, gap);
            }
            ImGui::Spacing();
        }
        const char* row4[4] = { kq9e::tr("SHIFT"), kq9e::tr("SPACE"), kq9e::tr("DEL"), kq9e::tr("DONE") };
        float widths[4] = { keyW, keyW * 3.f + gap * 2.f, keyW, keyW };
        for (int c = 0; c < 4; c++) {
            bool sel = (console_osk_row == 4 && console_osk_col == c);
            bool shiftOn = (c == 0 && console_osk_shift);
            ImVec4 btn = sel ? selectedBtn : (shiftOn ? shiftOnBtn : normalBtn);
            ImVec4 txt = (sel || shiftOn) ? (sel ? selectedTxt : normalTxt) : normalTxt;
            ImGui::PushStyleColor(ImGuiCol_Button, btn);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, btn);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, btn);
            ImGui::PushStyleColor(ImGuiCol_Text, txt);
            ImGui::Button(row4[c], ImVec2(widths[c], keyH));
            ImGui::PopStyleColor(4);
            if (c < 3) ImGui::SameLine(0.f, gap);
        }
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.85f, 0.85f, 0.7f, 1.f),
            kq9e::tr("Cross Type   Circle Close   Square Delete   Triangle Space   Start Done"));
        ImGui::End();
    }
#endif

    void draw_console_online_page() {
        set_console_hint_mode();
        kq9e::net::ui_tick();
        kq9e::OnlineSnapshot snap=online.snapshot();
        const char* scene=std::getenv("KQ9E_UI_SCENE");
        const bool capture_scene=scene&&std::string(scene).rfind("console-online-",0)==0;
        if (!capture_scene && !snap.in_room) {
            online.tick_browser();
            snap=online.snapshot();
        }
        if(capture_scene) {
            snap.relay_ok=true;
            snap.relay_failed=false;
            snap.relay_heard=true;
            snap.relay_silent_ms=0;
            snap.rooms={{"Chambers Run","Hero",2,4,false,false},{"Death Mountain 100%","Link",1,4,true,false},{"Realm of Memories","Zelda",3,4,false,true}};
            if(std::string(scene)=="console-online-delete-relay-confirm")
                snap.relays={{"Local","127.0.0.1",27400},{"Public","relay.example",27400}};
        }
        if(scene&&std::string(scene)=="console-online-room") {
            snap.in_room=true; snap.room_name="Chambers Run"; snap.is_host=true;
            snap.seats={{0,"Hero",18,true,true,1},{1,"Link",42,false,false,2},{2,"Zelda",67,false,false,1}};
            snap.chat={{"Hero","Welcome to the Chambers! Meet by the entrance.",false},
                {"","Link joined the room.",true},{"Link","Ready when everyone is here.",false},
                {"Zelda","I found a chest on the north path; want to explore together?",false},
                {"","Zelda joined the room.",true},{"Hero","Sounds good. Let’s begin after one more check!",false}};
        }
        float osk_inset = 0.f;
#ifdef __PROSPERO__
        if (console_osk_open) {
            ImVec2 _osz = console_osk_size();
            ImGuiIO& _io = ImGui::GetIO();
            const float _sc = std::max(0.25f, std::min(_io.DisplaySize.x / 1280.f, _io.DisplaySize.y / 800.f));
            osk_inset = _osz.y + 16.f * _sc;
        }
#endif
        kq9e::console_ui::LayoutStats stats{};
        if(snap.in_room) stats=kq9e::console_ui::draw_online_room(snap,console_online_dialog,snap.notice,osk_inset);
        else kq9e::console_ui::draw_online(snap,console_room_selection);
        if(console_online_dialog.dialog!=kq9e::console_ui::OnlineDialog::None)
            stats=kq9e::console_ui::draw_online_dialog(snap,console_online_dialog,osk_inset);
#ifdef __PROSPERO__
        if (console_osk_open) draw_console_osk();
#endif
        sync_console_text_input();
        if(const char* shot=std::getenv("KQ9E_UI_SHOT")) {
            std::ofstream log(std::string(shot)+".layout.txt");
            log<<"scene="<<(scene?scene:"console-online-rooms")<<"\nOVERLAP_COUNT="<<stats.overlaps
               <<"\ntext_outside_content="<<stats.text_outside
               <<"\noutside_safe="<<stats.outside_safe<<"\n";
        }
    }

    // One UI frame over the current game picture.
    void draw_console_prefs_page() {

                using namespace kq9e::console_ui;
                set_console_hint_mode();
                std::vector<PrefRow> rows;
                const auto languages = game_region ? kq9e::languages_for_region(*game_region)
                    : std::span<const kq9e::GameLanguage>(kq9e::kAllGameLanguages);
                const auto language_it = std::find_if(languages.begin(), languages.end(),
                    [&](const auto& item) { return item.id == settings.language; });
                const std::string language_name = language_it == languages.end() ? "English" : language_it->name;
                if (console_prefs.tab == int(PrefTab::General)) {
                    rows = {
                        {PrefRowType::Text, kq9e::tr("Netplay name"),  (console_prefs_edit != CPE_None)  ? settings.player_name :
                            (settings.player_name.empty() ? kq9e::tr("Player") : settings.player_name), 0,
                             (console_prefs_edit != CPE_None)  ? kq9e::tr("Type your name; Enter to finish") : kq9e::tr("Press A to edit your name in online rooms")},
                        {PrefRowType::Toggle, kq9e::tr("Pause the game while menus are open"), settings.pause_in_menus ? kq9e::tr("On") : kq9e::tr("Off"), 0, kq9e::tr("While a menu is open, the game waits.")},
                        {PrefRowType::Toggle, kq9e::tr("Console UI"), settings.console_ui ? kq9e::tr("On") : kq9e::tr("Off"), 0, kq9e::tr("Controller-first home screen and menus")},
                        {PrefRowType::Choice, kq9e::tr("Language"), language_name, 0, kq9e::tr("Sets the game and interface language. Game text changes the next time the game starts.")},
                        {PrefRowType::Toggle, kq9e::tr("Allow direct connections"), settings.direct ? kq9e::tr("On") : kq9e::tr("Off"), 0, kq9e::tr("Allow direct peer connections")},
                        {PrefRowType::Toggle, kq9e::tr("RetroAchievements"), settings.ra_enabled ? kq9e::tr("On") : kq9e::tr("Off"), 0, kq9e::tr("Takes effect next time you start the game.")}
                    };
                    if (settings.ra_enabled) {
                        if (kq9e::ra::user().empty()) {
                            rows.push_back({PrefRowType::Text, kq9e::tr("RA user name"),
                                ra_user_buf[0] ? std::string(ra_user_buf.data()) : std::string(kq9e::tr("Press A to edit")), 0,
                                kq9e::tr("RetroAchievements user name")});
                            rows.push_back({PrefRowType::Text, kq9e::tr("RA password"),
                                ra_pass_buf[0] ? std::string(std::count_if(ra_pass_buf.begin(), ra_pass_buf.end(),
                                    [](char ch){ return ch != '\0' && (static_cast<unsigned char>(ch) & 0xC0) != 0x80; }), '*')
                                    : std::string(kq9e::tr("Press A to edit")), 0,
                                kq9e::tr("RetroAchievements password")});
                            rows.push_back({PrefRowType::Button, kq9e::tr("Sign In"), "", 0, kq9e::tr("Sign in to RetroAchievements")});
                            if (!ra_signin_error.empty())
                                rows.push_back({PrefRowType::Info, kq9e::tr("Sign-in error"), ra_signin_error, 0, ""});
                        } else {
                            rows.push_back({PrefRowType::Info, kq9e::tr("Signed in as"), kq9e::ra::user(), 0, ""});
                            rows.push_back({PrefRowType::Button, kq9e::tr("Sign Out"), "", 0, kq9e::tr("Sign out of RetroAchievements")});
                            rows.push_back({PrefRowType::Button, kq9e::tr("Achievements"), "", 0, kq9e::tr("View achievements")});
                        }
                    }
                } else if (console_prefs.tab == int(PrefTab::Audio)) {
                    const auto slider = [](const char* label, int value, const char* help) {
                        return PrefRow{PrefRowType::Slider, label, std::to_string(value) + "%", value, help};
                    };
                    rows = {slider(kq9e::tr("Master volume"), settings.volume, kq9e::tr("Overall audio level")),
                            slider(kq9e::tr("Music"), settings.music_volume, kq9e::tr("Music, fanfares and jingles")) ,
                            slider(kq9e::tr("Sound effects"), settings.sfx_volume, kq9e::tr("Sound effects")) ,
                            slider(kq9e::tr("Low-health beeps"), settings.low_health_volume, kq9e::tr("Repeating low-health warning")) ,
                            {PrefRowType::Toggle, kq9e::tr("Mute"), settings.mute ? kq9e::tr("On") : kq9e::tr("Off"), 0, kq9e::tr("Mute all audio")}};
                } else if (console_prefs.tab == int(PrefTab::Video)) {
                    const int filter = std::clamp(settings.filter, 0, int(kq9e::ScreenFilter::Count) - 1);
                    const auto renderer_label = [&]() -> const char* {
                        if (settings.renderer == "auto") return kq9e::tr("Auto");
                        if (settings.renderer == "software") return kq9e::tr("Software");
                        if (settings.renderer == "direct3d12") return "Direct3D 12";
                        if (settings.renderer == "direct3d11") return "Direct3D 11";
                        if (settings.renderer == "opengl") return "OpenGL";
                        return "Vulkan";
                    };
                    rows = {
                        {PrefRowType::Choice, kq9e::tr("Screen layout"), kq9e::layout_name(settings.layout), 0,
                         kq9e::tr("Single screen hides one screen (press L2+R2 in game to switch to the other). Stacked shows both.")},
                        {PrefRowType::Toggle, kq9e::tr("Whole-number scaling only"), settings.integer_scale ? kq9e::tr("On") : kq9e::tr("Off"), 0,
                         kq9e::tr("Scale by whole-number multiples for the sharpest image.")},
                        {PrefRowType::Choice, kq9e::tr("Filter"), kq9e::filter_name(kq9e::ScreenFilter(filter)), 0,
                         kq9e::filter_help(kq9e::ScreenFilter(filter))},
                        {PrefRowType::Slider, kq9e::tr("Filter strength"), std::to_string(settings.filter_strength) + "%",
                         settings.filter_strength, kq9e::tr("Adjust the selected filter strength.")},
                        {PrefRowType::Toggle, kq9e::tr("Smooth pixels"), settings.smooth ? kq9e::tr("On") : kq9e::tr("Off"), 0,
                         kq9e::tr("Applies linear filtering when Filter is None.")}
#ifndef __PROSPERO__
                        ,{PrefRowType::Toggle, kq9e::tr("Fullscreen (F11)"), settings.fullscreen ? kq9e::tr("On") : kq9e::tr("Off"), 0,
                           kq9e::tr("Fullscreen window (F11 or Alt+Enter).")},
                         {PrefRowType::Choice, kq9e::tr("Renderer"), renderer_label(), 0, kq9e::tr("Renderer changes take effect next start. Filters require Vulkan (or Auto).")},
                         {PrefRowType::Toggle, kq9e::tr("Prefer power-saving GPU"), settings.gpu_low_power ? kq9e::tr("On") : kq9e::tr("Off"), 0,
                          kq9e::tr("Uses the integrated GPU on laptops with two GPUs (Vulkan / Direct3D 12). Windows Settings > Display > Graphics can also choose the GPU per app. Filters require Vulkan (or Auto). Takes effect next start.")}
#endif
                    };
                    if (!filters.available()) {
                        rows[2].type = PrefRowType::Info;
                        rows[2].value = kq9e::tr("Unavailable (needs Vulkan)");
                        rows[2].help = kq9e::tr("Filters require Vulkan (or Auto).");
                        rows[3].type = PrefRowType::Info;
                        rows[3].value = kq9e::tr("Unavailable (needs Vulkan)");
                        rows[3].help = kq9e::tr("Filters require Vulkan (or Auto).");
                    }
                } else {
                    // Bindings device selector: only one device's 12 rows are shown at a time.
                    rows.push_back({PrefRowType::Choice, kq9e::tr("Bindings"),
                        console_controls_pad ? kq9e::tr("Gamepad") : kq9e::tr("Keyboard"), 0,
                        kq9e::tr("Switch between keyboard and gamepad bindings.")});
                    if (!console_controls_pad) {
                        for (int b = 0; b < kq9e::BtnCount; ++b) {
                            const std::string name = kq9e::button_info(b).name;
                            const bool capturing = capture_key == b;
                            std::string help = kq9e::tr("Press A, then press the key to bind.");
                            if (capturing) {
                                help = kq9e::tr("Bind: press a key. Hold Esc ~2.5 s to cancel; Backspace clears.");
                                if (console_cancel_hold.down) {
                                    const float progress = console_cancel_hold.progress(SDL_GetTicks());
                                    help = progress >= 0.999f ? kq9e::tr("Cancelling...") :
                                        "Hold Esc to cancel: " +
                                        std::to_string(int(std::ceil((1.f - progress) * 2.5f))) + " s...";
                                }
                            }
                            rows.push_back({PrefRowType::Text, name,
                                capturing ? kq9e::tr("Press a key...") :
                                    (settings.keys[b] == SDLK_UNKNOWN ? kq9e::tr("None") : SDL_GetKeyName(settings.keys[b])), 0,
                                std::move(help)});
                        }
                    } else {
                        for (int b = 0; b < kq9e::BtnCount; ++b) {
                            const std::string name = kq9e::button_info(b).name;
                            const bool capturing = capture_pad == b;
                            std::string help = kq9e::tr("Press A, then press a gamepad button to bind.");
                            if (capturing) {
                                help = kq9e::tr("Bind: press a button. Hold Back ~2.5 s to cancel.");
                                if (console_cancel_hold.down) {
                                    const float progress = console_cancel_hold.progress(SDL_GetTicks());
                                    help = progress >= 0.999f ? kq9e::tr("Cancelling...") :
                                        "Hold Back to cancel: " +
                                        std::to_string(int(std::ceil((1.f - progress) * 2.5f))) + " s...";
                                }
                            }
                            rows.push_back({PrefRowType::Text, name,
                                capturing ? kq9e::tr("Press a button...") : kq9e::pad_input_label(pad_slot(b), pad_family()), 0,
                                std::move(help)});
                        }
                    }
                    rows.push_back({PrefRowType::Toggle, kq9e::tr("Left stick also moves"),
                        settings.stick_moves ? kq9e::tr("On") : kq9e::tr("Off"), 0, kq9e::tr("Use the left stick for menu navigation.")});
                    rows.push_back({PrefRowType::Button, kq9e::tr("Reset keyboard"), "", 0, kq9e::tr("Restore default keyboard bindings.")});
                    rows.push_back({PrefRowType::Button, kq9e::tr("Reset gamepad"), "", 0, kq9e::tr("Restore default gamepad bindings.")});
                    rows.push_back({PrefRowType::Info, kq9e::tr("Hotkeys"), "", 0,
                        kq9e::tr("F11 fullscreen, F2 cycle layout, F3 swap screens")});
                }
                const std::string notice = update_result.state == kq9e::UpdateState::Available
                    ? "Update available: " + update_result.latest_tag : "";
                float prefs_osk_inset = 0.f;
#ifdef __PROSPERO__
                if (console_osk_open &&  (console_prefs_edit != CPE_None) ) {
                    ImVec2 _osz = console_osk_size();
                    ImGuiIO& _io = ImGui::GetIO();
                    const float _sc = std::max(0.25f, std::min(_io.DisplaySize.x / 1280.f, _io.DisplaySize.y / 800.f));
                    prefs_osk_inset = _osz.y + 16.f * _sc;
                }
#endif
                const auto events = draw_preferences(console_prefs, console_prefs_input, rows,
                                                       notice, update_result.html_url, prefs_osk_inset);
                console_prefs_input = {};
                const auto change = [&] { settings_changed(); };
                const auto toggle = [&](int row) {
                    if (console_prefs.tab == int(PrefTab::General)) {
                        switch (row) {
                        case 1: settings.pause_in_menus = !settings.pause_in_menus; break;
                        case 2:
                            settings.console_ui = !settings.console_ui;
                            change();
                            if (!settings.console_ui) {
                                close_console_prefs();
                                console_home = false;
                                suppress_game_input_frame = true;
                            }
                            return;
                        case 4:
                            settings.direct = !settings.direct;
                            kq9e::net::set_direct(settings.direct);
                            break;
                        case 5:
                            settings.ra_enabled = !settings.ra_enabled;
                            break;
                        default: return;
                        }
                    } else if (console_prefs.tab == int(PrefTab::Audio) && row == 4) {
                        settings.mute = !settings.mute;
                    } else if (console_prefs.tab == int(PrefTab::Video)) {
                        if (!filters.available() && (row == 2 || row == 3)) return;
                        if (row == 0) {
                            set_layout(kq9e::Layout(step_prefs_option(
                                int(settings.layout), 1, kq9e::kLayoutCount)));
                            return;
                        }
                        else if (row == 2) settings.integer_scale = !settings.integer_scale;
                        else if (row == 4) settings.smooth = !settings.smooth;
#ifndef __PROSPERO__
                        else if (row == 5) settings.fullscreen = !settings.fullscreen;
                        else if (row == 7) settings.gpu_low_power = !settings.gpu_low_power;
#endif
                        else return;
                    } else if (console_prefs.tab == int(PrefTab::Controls) && row == 13) {
                        settings.stick_moves = !settings.stick_moves;
                    } else if (console_prefs.tab == int(PrefTab::Controls) && row == 0) {
                        console_controls_pad = !console_controls_pad;
                    } else return;
                    change();
                };
                const auto change_choice = [&](int delta) {
                    const int count = int(languages.size());
                    if (!count) return;
                    int selected = 0;
                    for (int i = 0; i < count; ++i)
                        if (languages[size_t(i)].id == settings.language) selected = i;
                    selected = step_prefs_option(selected, delta, count);
                    settings.language = languages[size_t(selected)].id;
                    kq9e::set_ui_language(settings.language);
                    change();
                };
                const auto change_video = [&](int row, int delta) {
                    if (!filters.available() && (row == 2 || row == 3)) return;
                    if (row == 0) {
                        set_layout(kq9e::Layout(step_prefs_option(int(settings.layout), delta, kq9e::kLayoutCount)));
                    } else if (row == 2) {
                        settings.filter = step_prefs_option(settings.filter, delta, int(kq9e::ScreenFilter::Count));
                    } else if (row == 3) {
                        settings.filter_strength = step_prefs_slider(settings.filter_strength, delta, 0, 100);
                    } else if (row == 6) {
                        std::vector<const char*> available{"auto", "vulkan"};
#if defined(_WIN32) && !defined(__PROSPERO__)
                        available = {"auto", "vulkan", "direct3d12", "direct3d11", "opengl", "software"};
#else
                        available = {"auto", "vulkan", "opengl", "software"};
#endif
                        int at = 0;
                        for (int i = 0; i < int(available.size()); ++i) if (settings.renderer == available[size_t(i)]) at = i;
                        settings.renderer = available[size_t(step_prefs_option(at, delta, int(available.size())))];
                    } else return;
                    change();
                };
                if ( (console_prefs_edit != CPE_None)  && (events.back || events.activate_row == 0)) {
                    if (events.back) {
                        if (console_prefs_edit == CPE_PlayerName && settings.player_name != console_prefs_edit_before) {
                            settings.player_name = console_prefs_edit_before;
                            kq9e::net::set_player_name(settings.player_name);
                            change();
                        } else if (console_prefs_edit == CPE_RaUser) {
                            std::snprintf(ra_user_buf.data(), ra_user_buf.size(), "%s", console_prefs_edit_before.c_str());
                        } else if (console_prefs_edit == CPE_RaPass) {
                            std::snprintf(ra_pass_buf.data(), ra_pass_buf.size(), "%s", console_prefs_edit_before.c_str());
                        }
                    }
                    console_prefs_edit_before.clear();
                    console_prefs_edit = CPE_None;
                    SDL_StopTextInput(window);
#ifdef __PROSPERO__
                    console_osk_open = false;
#endif
                } else if (events.activate_row >= 0) {
                    const int row = events.activate_row;
                    if (console_prefs.tab == int(PrefTab::General) && row == 0) {
                        console_prefs_edit_before = settings.player_name;
                         console_prefs_edit = CPE_PlayerName;
                        SDL_StartTextInput(window);
#ifdef __PROSPERO__
                        console_osk_open = true; console_osk_row = 0; console_osk_col = 0; console_osk_shift = false;
#endif
                    } else if (console_prefs.tab == int(PrefTab::General) && row == 3) change_choice(1);
                    else if (console_prefs.tab == int(PrefTab::General) && settings.ra_enabled && kq9e::ra::user().empty() && row == 6) {
                        console_prefs_edit_before = ra_user_buf.data();
                        console_prefs_edit = CPE_RaUser;
                        SDL_StartTextInput(window);
#ifdef __PROSPERO__
                        console_osk_open = true; console_osk_row = 0; console_osk_col = 0; console_osk_shift = false;
#endif
                    } else if (console_prefs.tab == int(PrefTab::General) && settings.ra_enabled && kq9e::ra::user().empty() && row == 7) {
                        console_prefs_edit_before = ra_pass_buf.data();
                        console_prefs_edit = CPE_RaPass;
                        SDL_StartTextInput(window);
#ifdef __PROSPERO__
                        console_osk_open = true; console_osk_row = 0; console_osk_col = 0; console_osk_shift = false;
#endif
                    } else if (console_prefs.tab == int(PrefTab::General) && settings.ra_enabled && kq9e::ra::user().empty() && row == 8
                               && kq9e::ra::enabled() && kq9e::ra::status() != kq9e::ra::StatusSigningIn) {
                        ra_signin_error.clear();
                        kq9e::ra::login(ra_user_buf.data(), ra_pass_buf.data());
                        std::fill(ra_pass_buf.begin(), ra_pass_buf.end(), '\0');
                    } else if (console_prefs.tab == int(PrefTab::General) && settings.ra_enabled && !kq9e::ra::user().empty() && row == 7) {
                        kq9e::ra::logout(); ra_list_dirty = true; ra_achievement_cache.clear();
                    } else if (console_prefs.tab == int(PrefTab::General) && settings.ra_enabled && !kq9e::ra::user().empty() && row == 8) {
                        show_ra_achievements = true;
                    }
                    else if (console_prefs.tab == int(PrefTab::Video) && (row == 2 || row == 6)) change_video(row, 1);
                    else if (console_prefs.tab == int(PrefTab::Controls) && row == 0) {
                        console_controls_pad = !console_controls_pad;
                    } else if (console_prefs.tab == int(PrefTab::Controls) && row == 13) {
                        settings.stick_moves = !settings.stick_moves;
                        change();
                    } else if (console_prefs.tab == int(PrefTab::Controls) && row == 14) {
                        settings.reset_keys();
                        change();
                    } else if (console_prefs.tab == int(PrefTab::Controls) && row == 15) {
                        settings.reset_pad();
                        change();
                    } else if (console_prefs.tab == int(PrefTab::Controls) && row >= 1 && row <= kq9e::BtnCount) {
                        if (!console_controls_pad) {
                            capture_key = row - 1;
                            capture_pad = -1;
                        } else {
                            capture_pad = row - 1;
                            capture_key = -1;
                        }
                    }
                    else toggle(row);
                }
                if (events.adjust_row >= 0 && events.adjust_delta) {
                    const int row = events.adjust_row;
                    if (console_prefs.tab == int(PrefTab::General) && row == 3) change_choice(events.adjust_delta);
                    else if (console_prefs.tab == int(PrefTab::Controls) && row == 0 && events.adjust_delta != 0) {
                        console_controls_pad = !console_controls_pad;
                    }
                    else if (console_prefs.tab == int(PrefTab::Video) && row == 7) toggle(row);
                    else if (console_prefs.tab == int(PrefTab::Video)) change_video(row, events.adjust_delta);
                    else if (console_prefs.tab == int(PrefTab::Audio)) {
                        int* value = row == 0 ? &settings.volume : row == 1 ? &settings.music_volume :
                                     row == 2 ? &settings.sfx_volume : row == 3 ? &settings.low_health_volume : nullptr;
                        if (value) {
                            *value = step_prefs_slider(*value, events.adjust_delta, 0, 100);
                            change();
                        }
                    }
                }
                if (events.back) close_console_prefs();
    }

    // A newer official relay list (from the cache at boot, or the background fetch) replaces the
    // official entries in settings.ini; the player's own relays are left alone.
    void apply_relay_directory() {
        const auto relays = relay_directory.poll();
        if (relays.generation == applied_relay_generation) {
            if (!relays.error.empty() && !relay_error_logged) {
                relay_error_logged = true;
                log("relays: fetch failed: " + relays.error);
            }
            return;
        }
        applied_relay_generation = relays.generation;
        relay_error_logged = false;
        const size_t count = relays.official.size();
        log("relays: official list from " + relays.source + " (" + std::to_string(count) +
            (count == 1 ? " entry)" : " entries)"));
        if (!kq9e::merge_official_relays(settings, relays.official)) return;
        if (!kq9e::save_settings(settings_path, settings)) log("relays: could not save settings.ini");
        online.relays_changed();
        if (console_online && settings.console_ui) online.refresh_rooms();
    }

    void render() {
        last_ui_ms.store(uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count()), std::memory_order_relaxed);
        const auto update = update_checker.poll();
        if (update.state == kq9e::UpdateState::Available && !update_result_logged) {
            log("update available: " + update.latest_tag);
            SDL_Log("update available: %s", update.latest_tag.c_str());
            update_result_logged = true;
        } else if (update.state == kq9e::UpdateState::Failed && !update_result_logged) {
            log("update check failed: " + update.error);
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "update check failed: %s", update.error.c_str());
            update_result_logged = true;
        }
        update_result = update;
        apply_relay_directory();
        if (const char* forced = std::getenv("KQ9E_UI_UPDATE_TAG"); forced && *forced) {
            update_result.state = kq9e::UpdateState::Available;
            update_result.latest_tag = forced;
            update_result.html_url = "https://github.com/Shabbypenguin/FSAE-Recomp/releases";
        }
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        if (settings.console_ui && console_prefs_open) {
            draw_console_prefs_page();
#ifdef __PROSPERO__
            if (console_osk_open &&  (console_prefs_edit != CPE_None) ) draw_console_osk();
#endif
        } else if (console_online && settings.console_ui) {
            draw_console_online_page();
        } else if (console_home && settings.console_ui) {
            set_console_hint_mode();
            const std::string notice = update_result.state == kq9e::UpdateState::Available
                ? "Update available: " + update_result.latest_tag : "";
            const auto action = kq9e::console_ui::draw(console_selection, console_quit_progress, notice,
                                                       update_result.html_url);
            if (action != kq9e::console_ui::Action::None) activate_console_item(action);
        } else {
            draw_menu_bar();
        }
        draw_prefs();
        // [MODS] Draw in-app Mods manager window.
        draw_mods();
        draw_ra_achievements();
        draw_help();
        draw_confirm();
        online.tick();
        online.draw();
        online.draw_overlay();
        draw_message();
        draw_game_swap_hint();
        draw_save_warning();
        ImGui::Render();

        layout();
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        if (game_started && !(console_home && settings.console_ui)) {
            const kq9e::ScreenFilter f = kq9e::ScreenFilter(settings.filter);
            const SDL_FRect* rects[2] = {&top_rect, &bottom_rect};
            for (int s = 0; s < 2; s++) {
                if (rects[s]->w <= 0) continue;
                SDL_SetTextureScaleMode(screens[s], settings.smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
                // (the rectangles are in output pixels: layout() works from SDL_GetRenderOutputSize)
                const bool on = filters.begin(f, s, screens[s], rects[s]->w, rects[s]->h, settings.filter_strength / 100.f);
                SDL_RenderTexture(renderer, screens[s], nullptr, rects[s]);
                if (on) filters.end();
            }
            draw_cursor();
        }
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);
    }

    bool stopping() const { return quit || restart; }

    // ---- ntr::Host ----

    bool on_frame(const ntr::Frame& f) override {
        emulated_frames.fetch_add(1, std::memory_order_relaxed);
        const uint64_t frame_now = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        last_frame_ms.store(frame_now, std::memory_order_relaxed);
        if (settings.console_ui && !console_home && !gameplay_entry_logged) {
            log("gameplay: entered from console home");
            gameplay_entry_logged = true;
        } else if (!settings.console_ui && !desktop_gameplay_entry_logged && !ui_blocks_game()) {
            log("gameplay: entered after setup");
            desktop_gameplay_entry_logged = true;
        }
        if (!game_hint_until && !ui_blocks_game())
            game_hint_until = SDL_GetTicksNS() + 5'000'000'000ull;
        game_started = true;
        // Rollback re-running frames after a wrong guess: as fast as possible, nothing shown or sampled (the recorded
        // input is replayed by rollback_point).
        if (kq9e::net::rollback_rerunning()) {
            uint64_t hf = 0;
            kq9e::net::rollback_point({}, hf);
            return true;
        }
        if (settings.ra_enabled && kq9e::ra::enabled()) {
            kq9e::ra::frame();
            process_ra_notices();
        }
        if (f.top && f.bottom) {
            void* px;
            int pitch;
            for (int s = 0; s < 2; s++)
                if (SDL_LockTexture(screens[s], nullptr, &px, &pitch)) {
                    const uint32_t* src = s ? f.bottom : f.top;
                    for (int y = 0; y < 192; y++) std::memcpy(static_cast<uint8_t*>(px) + size_t(y) * pitch, src + y * 256, 1024);
                    SDL_UnlockTexture(screens[s]);
                }
        }
        handle_events();
        poll_dialog();
        tick_console_ui();
        if (settings.console_ui) set_console_hint_mode();
        render();

        // The launcher always suspends the guest; the in-game Online overlay keeps multiplayer running.
        bool paused_audio_for_ui=false;
        const bool paused_in_ui = (settings.console_ui && console_home) ||
            (settings.pause_in_menus && !settings.console_ui && !kq9e::net::online() && ui_blocks_game());
        in_gameplay.store(!paused_in_ui && !console_home && !console_prefs_open && !console_online &&
                          !show_prefs && !show_about && !show_mods && !ui_blocks_game(),
                          std::memory_order_relaxed);
        while (((settings.console_ui && console_home) ||
                (settings.pause_in_menus && !settings.console_ui && !kq9e::net::online() && ui_blocks_game())) &&
               !stopping()) {
            in_gameplay.store(false, std::memory_order_relaxed);
            if(audio&&!paused_audio_for_ui&&!SDL_AudioStreamDevicePaused(audio))
                paused_audio_for_ui=SDL_PauseAudioStreamDevice(audio);
            SDL_Delay(15);
            if (settings.ra_enabled && kq9e::ra::enabled()) {
                static Uint64 ra_idle_last = 0;
                if (SDL_GetTicksNS() - ra_idle_last > 1000000000ull) { kq9e::ra::idle(); ra_idle_last = SDL_GetTicksNS(); }
                if (settings.ra_enabled && kq9e::ra::enabled()) process_ra_notices();
            }
            handle_events();
            poll_dialog();
            tick_console_ui();
            render();
            next_frame = SDL_GetTicksNS();
        }
        if(paused_audio_for_ui&&audio&&!SDL_ResumeAudioStreamDevice(audio))
            SDL_Log("Could not resume audio after console UI pause: %s",SDL_GetError());
        in_gameplay.store(!console_home && !console_prefs_open && !console_online &&
                          !show_prefs && !show_about && !show_mods && !ui_blocks_game(),
                          std::memory_order_relaxed);
        // Online: held between frames while a player's data is missing (a slow or dropped connection). The game never
        // sees the gap; the UI keeps going (the countdown and "Return to lobby" are in the online window's overlay).
        // Holding Start (keyboard or controller) for 1.5 s presses "Return to lobby" in the drop popup.
        in_gameplay.store(false, std::memory_order_relaxed);
        uint64_t start_since = 0;
        const auto hold_t0 = std::chrono::steady_clock::now();
        while (kq9e::net::holding() && !stopping()) {
            kq9e::net::idle();
            SDL_Delay(4);
            handle_events();
            poll_dialog();
            tick_console_ui();
            const auto kind = kq9e::net::hold_info().kind;
            const bool popup = kind == kq9e::net::HoldKind::Away || kind == kq9e::net::HoldKind::SelfLost;
            const bool block_game_input=ui_blocks_game();
            const uint32_t held = (block_game_input || ImGui::GetIO().WantTextInput ? 0 : key_buttons()) |
                                  (block_game_input ? 0 : pad_buttons());
            const uint64_t now = SDL_GetTicksNS();
            if (popup && (held & kq9e::button_info(kq9e::BtnStart).mask)) {
                if (!start_since) start_since = now;
                online.hold_progress = float(double(now - start_since) / 1.5e9);
                if (online.hold_progress >= 1.f) {
                    kq9e::net::return_to_lobby();
                    start_since = 0;
                    online.hold_progress = 0;
                }
            } else {
                start_since = 0;
                online.hold_progress = 0;
            }
            render();
            next_frame = SDL_GetTicksNS();
        }
        kq9e::net::net_note_outer_hold_us(
            uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - hold_t0).count()));
        online.hold_progress = 0;
        if (stopping()) return false;
        in_gameplay.store(!console_home && !console_prefs_open && !console_online &&
                          !show_prefs && !show_about && !show_mods && !ui_blocks_game(),
                          std::memory_order_relaxed);

        // Keyboard: not while typing in a text box (chat, names). Controller: only blocked by the windows that pause.
        const bool game_input = !ui_blocks_game() && !suppress_game_input_frame;
        const bool key_input = game_input && !ImGui::GetIO().WantTextInput;
        const bool requested_swap = swap_pressed();
        if (requested_swap && key_input &&
            (!settings.console_ui || !physical_pad_button(SDL_GAMEPAD_BUTTON_RIGHT_STICK)))
            swap_screens();
        uint32_t keys = (key_input ? key_buttons() : 0) | (game_input ? pad_buttons() : 0);
        if (swallow_start_select) keys &= ~(kq9e::button_info(kq9e::BtnStart).mask |
                                            kq9e::button_info(kq9e::BtnSelect).mask);
        if (suppress_game_input_frame) keys = 0;
        suppress_game_input_frame = false;
        rt->set_buttons(keys, keys & ~last_held);
        const uint32_t prev_held = last_held;
        last_held = keys;
        float mx, my;
        int tx = 0, ty = 0;
        bool hit = false;
        if (touching && game_input && !ImGui::GetIO().WantCaptureMouse) {
            SDL_GetMouseState(&mx, &my);
            hit = to_touch(mx, my, tx, ty);
        }
        if (!hit && game_input && bottom_rect.w > 0 && touchpad_pressed()) {
            tx = int(cur_x);
            ty = int(cur_y);
            hit = true;
            cursor_until = SDL_GetTicksNS() + kCursorShowNs;
        }
        if (hit) rt->touch(tx, ty);
        else rt->release_touch();

        // Rollback: save the machine at this frame boundary (or, after a wrong guess, go back: then this returns, true,
        // in the frame that state was saved in, and the frames since run again).
        {
            kq9e::net::RbInput live;
            live.held = keys;
            live.pressed = keys & ~prev_held;
            live.tx = hit ? tx : -1;
            live.ty = ty;
            uint64_t hf = 0;
            if (kq9e::net::rollback_point(live, hf)) return true;
        }

        // Pace to the DS frame rate; let the audio queue (about 3 frames) absorb jitter.
        next_frame += Uint64(kFrameSeconds * 1e9);
        const Uint64 now = SDL_GetTicksNS();
        if (next_frame > now) SDL_DelayPrecise(next_frame - now);
        else if (now - next_frame > Uint64(0.1e9)) next_frame = now;  // fell behind: don't try to catch up
        return true;
    }

    void on_audio(const int16_t* samples, size_t frames) override {
        if (!audio || kq9e::net::rollback_rerunning()) return;  // (frames run again after a rollback: heard already)
        if (SDL_GetAudioStreamQueued(audio) > 48000 * 4 / 4) SDL_ClearAudioStream(audio);  // over 250 ms behind
        SDL_PutAudioStreamData(audio, samples, int(frames * 4));
    }

    bool on_save(const uint8_t* data, size_t size) override {
        const std::vector<uint8_t> bytes(data, data + size);
        std::string error;
        if (write_file(save_path, bytes, &error)) {
            save_write_failed = false;
            return true;
        }
        save_write_failed = true;
        log("save failed: " + error);
        return false;
    }

    // Runtime diagnostics into the same log-<pid>.log the netplay layer writes: this is a windowed
    // build, so stderr goes nowhere, and that file is what we ask a player to send back.
    void on_log(const char* line) override { log(std::string("[runtime] ") + line); }
};

// The setup screen: asks for the ROM (file dialog or drag and drop) and builds the game. False if the player quits.
bool setup_screen(App& app, const fs::path& base, std::string reason, bool rebuild_now, fs::path initial_rom) {
    struct SetupNavConfig {
        ImGuiIO& io;
        ImGuiConfigFlags flags;
        explicit SetupNavConfig(ImGuiIO& value) : io(value), flags(value.ConfigFlags) {
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        }
        ~SetupNavConfig() { io.ConfigFlags = flags; }
    } nav_config(ImGui::GetIO());
    const char* scene_env = std::getenv("KQ9E_UI_SCENE");
    const std::string scene = scene_env ? scene_env : "";
    const bool dev = (scene.rfind("setup-", 0) == 0);
    const bool dev_console = (scene.rfind("setup-console-", 0) == 0);
    const std::string setup_scene = dev_console ? ("setup-" + scene.substr(14)) : scene;
    const bool console_setup = app.settings.console_ui && (!dev || dev_console);
    struct Shared {
        std::mutex m;
        std::string step, error, region_code;
        float progress = 0;
        bool done = false, ok = false;
    } sh;
    std::atomic<bool> cancel{false};
#ifdef __PROSPERO__
    pthread_t worker{};
    bool worker_started = false;
    auto join_worker = [&] {
        if (worker_started) {
            pthread_join(worker, nullptr);
            worker_started = false;
        }
    };
#else
    std::thread worker;
    auto join_worker = [&] {
        if (worker.joinable()) worker.join();
    };
#endif
    bool running = dev && (setup_scene == "setup-building");
    bool quit_requested = false, cancel_requested = false;
    fs::path pending_rom;
    const kq9e::RomRegion* pending_region = nullptr;
    auto start = [&](const fs::path& rom) {
        if (running) return;
        running = true;
        {
            std::lock_guard<std::mutex> l(sh.m);
            sh.done = false;
            sh.error.clear();
            sh.step.clear();
            sh.region_code.clear();
            sh.progress = 0;
        }
        auto setup_work = [&, rom] {
            try {
                app.log("[setup] worker start");
                kq9e::setup::Callbacks cb;
                cb.progress = [&](float f, const std::string& st) {
                    bool step_changed = false;
                    {
                        std::lock_guard<std::mutex> l(sh.m);
                        sh.progress = f;
                        step_changed = sh.step != st;
                        sh.step = st;
                    }
                    if (step_changed)
                        app.log(std::string("[setup] ") + std::to_string(int(f * 100)) + "% " + st);
                };
                cb.log = [&](const std::string& line) {
                    std::fprintf(stderr, "[setup] %s\n", line.c_str());
                    app.log(std::string("[setup] ") + line);
                };
                cb.region = [&](const std::string& code) {
                    std::lock_guard<std::mutex> l(sh.m);
                    sh.region_code = code;
                };
                cb.cancel = &cancel;
                const std::string err = kq9e::setup::run(app.base, app.data_dir, rom, cb);
                std::lock_guard<std::mutex> l(sh.m);
                sh.error = err;
                sh.ok = err.empty();
                sh.done = true;
            } catch (const std::exception& e) {
                std::lock_guard<std::mutex> l(sh.m);
                sh.error = std::string("Setup failed: ") + e.what();
                sh.ok = false;
                sh.done = true;
            } catch (...) {
                std::lock_guard<std::mutex> l(sh.m);
                sh.error = "Setup failed: unknown exception";
                sh.ok = false;
                sh.done = true;
            }
        };
#ifdef __PROSPERO__
        auto* task = new std::function<void()>(std::move(setup_work));
        pthread_attr_t attr;
        int rc = pthread_attr_init(&attr);
        if (rc == 0) {
            rc = pthread_attr_setstacksize(&attr, 8u << 20);
            if (rc == 0) rc = pthread_create(&worker, &attr, setup_worker_trampoline, task);
            pthread_attr_destroy(&attr);
        }
        if (rc == 0) {
            worker_started = true;
        } else {
            delete task;
            std::lock_guard<std::mutex> l(sh.m);
            sh.error = std::string("Could not start setup worker: ") + std::strerror(rc);
            sh.ok = false;
            sh.done = true;
        }
#else
        worker = std::thread(std::move(setup_work));
#endif
    };
    auto inspect = [&](const fs::path& rom) {
        if (running) return;
        const kq9e::setup::RomInfo info = kq9e::setup::inspect_rom(rom);
        if (!info.ok) {
            pending_rom.clear();
            pending_region = nullptr;
            {
                std::lock_guard<std::mutex> l(sh.m);
                sh.error = info.error;
            }
            reason = "Setup failed.";
            app.log(std::string("[setup] invalid ROM: ") + info.error);
            return;
        }
        pending_rom = rom;
        pending_region = info.region;
        {
            std::lock_guard<std::mutex> l(sh.m);
            sh.error.clear();
            sh.region_code = info.region->game_code;
        }
        reason.clear();
        const auto resolved = kq9e::resolve_language(*info.region, app.settings.language);
        if (app.settings.language != resolved.id) {
            app.settings.language = resolved.id;
            app.settings_changed();
        }
        app.log(std::string("[setup] ROM validated: ") + info.region->name + " (" + info.region->game_code + "), awaiting confirmation");
    };
    fs::path last_upload_path;
    uintmax_t last_upload_size = 0;
    fs::file_time_type last_upload_mtime{};
    Uint64 next_upload_scan = 0;
    auto scan_uploads = [&] {
        if (dev || running) return;
        auto consider_upload = [&](const fs::path& path, uintmax_t expected_size) {
            std::string ext = path.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext != ".nds" && ext != ".srl" && ext != ".dsi" && ext != ".cia") return false;
            std::error_code ec;
            if (!fs::is_regular_file(path, ec) || ec) return false;
            const auto size = fs::file_size(path, ec);
            if (ec || size != expected_size) return false;
            const auto mtime = fs::last_write_time(path, ec);
            if (ec) return false;
            if (path == last_upload_path && size == last_upload_size && mtime == last_upload_mtime) return true;
            last_upload_path = path;
            last_upload_size = size;
            last_upload_mtime = mtime;
            inspect(path);
            return true;
        };
        const fs::path manifest = app.data_dir / "latest.txt";
        if (FILE* file = std::fopen(manifest.string().c_str(), "rb")) {
            char buffer[1024];
            const size_t count = std::fread(buffer, 1, sizeof(buffer), file);
            const bool read_ok = std::ferror(file) == 0;
            std::fclose(file);
            if (read_ok) {
                const std::string contents(buffer, count);
                const auto first_newline = contents.find('\n');
                const auto second_newline = first_newline == std::string::npos
                                                ? std::string::npos
                                                : contents.find('\n', first_newline + 1);
                if (first_newline != std::string::npos) {
                    std::string file_name = contents.substr(0, first_newline);
                    std::string size_line = contents.substr(first_newline + 1,
                        (second_newline == std::string::npos ? contents.size() : second_newline) - first_newline - 1);
                    if (!file_name.empty() && file_name.back() == '\r') file_name.pop_back();
                    if (!size_line.empty() && size_line.back() == '\r') size_line.pop_back();
                    bool parsed_manifest = false;
                    try {
                        const auto expected_size = std::stoull(size_line);
                        parsed_manifest = true;
                        const fs::path upload_path(file_name);
                        std::string base_prefix = app.data_dir.lexically_normal().string();
                        if (base_prefix.empty() || (base_prefix.back() != '/' && base_prefix.back() != '\\'))
                            base_prefix.push_back(fs::path::preferred_separator);
                        const std::string normalized_path = upload_path.lexically_normal().string();
                        if (upload_path.is_absolute() && normalized_path.rfind(base_prefix, 0) == 0 &&
                            consider_upload(upload_path, expected_size))
                            return;
                    } catch (...) {
                    }
                    // A readable manifest is authoritative; don't inspect unrelated stale files.
                    if (parsed_manifest) return;
                }
            }
        }
        const fs::path uploads = app.data_dir / "uploads";
        std::error_code ec;
        if (!fs::is_directory(uploads, ec)) return;
        for (fs::directory_iterator it(uploads, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const fs::path path = it->path();
            const auto size = it->file_size(ec);
            if (ec) { ec.clear(); continue; }
            if (consider_upload(path, size)) break;
        }
    };
    auto pick = [&] {
        if (!kq9e::rom_server_url().empty()) {
            scan_uploads();
            return;
        }
        static const SDL_DialogFileFilter filters[] = {{"DS / DSi ROM or CIA", "nds;srl;dsi;cia"}, {"All files", "*"}};
        void* request = begin_dialog(app.dialog, 0);
        if (request) SDL_ShowOpenFileDialog(dialog_done, request, app.window, filters, 2, nullptr, false);
    };
    auto stop = [&] {
        cancel = true;
        cancel_requested = true;
        reason = "Cancelling setup…";
    };
    if (rebuild_now) start("");  // the ROM copy is there (an update changed how the game is built): no need to ask
    else if (!initial_rom.empty()) inspect(initial_rom);  // command-line ROM: validate, then confirm before building
    if (dev) {
        if (setup_scene == "setup-building") {
            std::lock_guard<std::mutex> l(sh.m);
            sh.progress = 0.12f;
            sh.step = "Analysing the game";
        } else if (setup_scene == "setup-error") {
            std::lock_guard<std::mutex> l(sh.m);
            sh.error = "Sample error: the recompiler could not translate the game (example wrapped error text for the UI screenshot).";
        } else if (setup_scene == "setup-amber") {
            reason = "Sample reason: the game has not been set up yet (amber box preview).";
        } else if (setup_scene == "setup-ask-banner") {
            reason = "The game has not been set up yet.";
        } else if (setup_scene == "setup-confirm-usa" || setup_scene == "setup-confirm-eu") {
            pending_region = (setup_scene == "setup-confirm-eu") ? &kq9e::kRomRegions[1] : &kq9e::kRomRegions[0];
            pending_rom = fs::path("C:/dummy/four-swords.nds");
            {
                std::lock_guard<std::mutex> l(sh.m);
                sh.region_code = pending_region->game_code;
            }
            const auto resolved = kq9e::resolve_language(*pending_region, app.settings.language);
            if (app.settings.language != resolved.id) app.settings.language = resolved.id;
        }
    }
    int dev_frame_count = 0;
    bool setup_window_focused = false;
    for (;;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && !app.first_key_logged &&
                !app.console_text_input && !app.console_online_dialog.field_active &&
                !app.console_online_dialog.chat_editing && !ImGui::GetIO().WantTextInput) {
                app.log(std::string("input: first key: ") + App::safe_key_name(e.key.key));
                app.first_key_logged = true;
            } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !app.first_mouse_logged) {
                app.log("input: first mouse click");
                app.first_mouse_logged = true;
            } else app.log_first_gamepad_input(e);
            if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) app.log("window focus gained");
            else if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                app.log("window focus lost");
            } else if (e.type == SDL_EVENT_WINDOW_MINIMIZED) {
                app.window_minimized.store(true, std::memory_order_relaxed);
                app.log("window minimized");
            } else if (e.type == SDL_EVENT_WINDOW_RESTORED) {
                app.window_minimized.store(false, std::memory_order_relaxed);
                app.log("window restored");
            }
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED) app.refresh_display_scale();
            if (e.type == SDL_EVENT_QUIT) {
                if (!dev) {
                    if (running) quit_requested = true, stop();
                    else return false;
                }
            }
            if (e.type == SDL_EVENT_DROP_FILE && !running) inspect(kq9e::path_from_utf8(e.drop.data));
            // SDL_EVENT_GAMEPAD_ADDED is reconciled after setup so the play loop owns the handle.
        }
        if (!dev && !running && SDL_GetTicks() >= next_upload_scan) {
            scan_uploads();
            next_upload_scan = SDL_GetTicks() + 500;
        }
        std::string picked;
        {
            std::lock_guard<std::mutex> l(app.dialog->m);
            if (app.dialog->ready && app.dialog->kind == 0) {
                app.dialog->ready = false;
                picked = app.dialog->path;
            }
        }
        if (!picked.empty()) inspect(kq9e::path_from_utf8(picked));
        std::string step, error, region_code;
        float progress;
        bool done;
        {
            std::lock_guard<std::mutex> l(sh.m);
            step = sh.step;
            error = sh.error;
            region_code = sh.region_code;
            progress = sh.progress;
            done = sh.done;
        }
        if (done && running) {
            join_worker();
            running = false;
            cancel = false;
            if (quit_requested) return false;
            if (cancel_requested) {
                cancel_requested = false;
                reason = "Setup was cancelled.";
                sh.error.clear();
                continue;
            }
            if (sh.ok) {
                if (const kq9e::RomRegion* region = kq9e::region_for_game_code(region_code)) {
                    app.game_region = region;
                    app.settings.language = kq9e::resolve_language(*region, app.settings.language).id;
                    app.settings_changed();
                }
                return true;
            }
            app.log(std::string("[setup] failed: ") + sh.error);
            reason = "Setup failed.";
        }

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        const float ui = kq9e::ui_scale();
        const float em = ImGui::GetFontSize();
        const float panel_w = console_setup
            ? std::min(920.f * ui, std::max(1.f, vp->WorkSize.x - 48.f * ui))
            : std::min(540.f * ui, std::max(1.f, vp->WorkSize.x - 24.f * ui));
        float panel_h;
        if (console_setup) {
            const float s = std::max(0.25f, std::min(vp->Size.x / 1280.f, vp->Size.y / 800.f));
            const float hint_bottom_offset = std::max(24.f * s, vp->Size.y * 0.05f);
            const float line_offset = hint_bottom_offset + 39.f * s;
            panel_h = std::max(1.f, std::min(900.f * ui, vp->Size.y - 2.f * (line_offset + 16.f * s)));
        } else {
            panel_h = std::max(1.f, std::min(620.f * ui, vp->WorkSize.y - 64.f * ui));
        }
        if (console_setup) {
            ImDrawList* background = ImGui::GetBackgroundDrawList();
            kq9e::console_ui::draw_backdrop(background, vp->Pos, vp->Size,
                std::max(.25f, std::min(vp->Size.x / 1280.f, vp->Size.y / 800.f)));
            kq9e::draw_compass_emblem(background,
                ImVec2(vp->Pos.x + vp->Size.x * .5f, vp->Pos.y + 26.f * ui), 14.f * ui);
        }
        if (console_setup) {
            ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.5f,
                                           vp->Pos.y + vp->Size.y * 0.5f),
                                    ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        } else {
            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
                                           vp->WorkPos.y + vp->WorkSize.y * 0.5f),
                                    ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        }
        ImGui::SetNextWindowSize(ImVec2(panel_w, panel_h), ImGuiCond_Always);
        const bool first_setup_frame = !setup_window_focused;
        if (first_setup_frame) {
            ImGui::SetNextWindowFocus();
            setup_window_focused = true;
        }
        if (console_setup) {
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0x13/255.f,0x1B/255.f,0x17/255.f,.97f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0xEF/255.f,0xE1/255.f,0xB9/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_TextDisabled, ImVec4(0xB1/255.f,0xA6/255.f,0x70/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0xD8/255.f,0xBC/255.f,0x63/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0x18/255.f,0x2A/255.f,0x1D/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0x2A/255.f,0x48/255.f,0x30/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0x35/255.f,0x58/255.f,0x38/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0x1F/255.f,0x39/255.f,0x29/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0x38/255.f,0x58/255.f,0x38/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0x43/255.f,0x65/255.f,0x40/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0x28/255.f,0x48/255.f,0x30/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0x3C/255.f,0x5A/255.f,0x3A/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0x48/255.f,0x67/255.f,0x43/255.f,1.f));
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0x44/255.f,0xA8/255.f,0x56/255.f,1.f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.f*ui,18.f*ui));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.f*ui);
        }
        ImGui::PushStyleColor(ImGuiCol_NavCursor,
                              ImVec4(0xF2 / 255.f, 0xC9 / 255.f, 0x73 / 255.f, 1.f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0xB8 / 255.f, 0x96 / 255.f, 0x44 / 255.f, 1.f));
        ImGui::Begin(console_setup ? "##SanctuarySetup" : "Setup", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize);
        ImGui::PopStyleColor();
        const ImVec2 window_pos = ImGui::GetWindowPos();
        const ImVec2 window_size = ImGui::GetWindowSize();
        const ImVec2 padding = ImGui::GetStyle().WindowPadding;
        g_debug_content = {{window_pos.x + padding.x, window_pos.y + padding.y},
                           {window_pos.x + window_size.x - padding.x, window_pos.y + window_size.y - padding.y}};
        g_debug_content_valid = true;
        ImGui::BeginChild("##setup-scroll", ImVec2(0, 0), false,
                          console_setup ? ImGuiWindowFlags_None : ImGuiWindowFlags_AlwaysVerticalScrollbar);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        g_debug_items.clear();
        auto record_setup_text = [&](const char* name) {
            if (std::getenv("KQ9E_UI_SHOT"))
                g_debug_items.emplace_back(std::string("text:") + name,
                                           DebugRect{ImGui::GetItemRectMin(), ImGui::GetItemRectMax()});
        };
        // Header: compass emblem, gold title (letter-spaced), muted subtitle, four-colour rule.
        {
            const float emblem = 28.f * ui;
            const float cx = ImGui::GetWindowPos().x + panel_w * 0.5f;
            ImVec2 cpos = ImGui::GetCursorScreenPos();
            const float cy = cpos.y + emblem * 0.5f;
            kq9e::draw_compass_emblem(dl, ImVec2(cx, cy), emblem);
            ImGui::Dummy(ImVec2(0, emblem + 6.f * ui));
            const char* title = "FOUR SWORDS RECOMP";
            ImFont* tf = kq9e::font_title();
            const float tsize = tf->FontSize;
            const float spacing = tsize * 0.12f;
            float tw = 0.f;
            for (const char* p = title; *p; ++p) {
                char buf[2] = { *p, 0 };
                tw += tf->CalcTextSizeA(tsize, FLT_MAX, 0.f, buf).x + spacing;
            }
            tw -= spacing;
            float x = ImGui::GetWindowPos().x + (panel_w - tw) * 0.5f;
            float y = ImGui::GetCursorScreenPos().y;
            ImU32 gold = IM_COL32(0xE2, 0xC1, 0x63, 255);
            for (const char* p = title; *p; ++p) {
                char buf[2] = { *p, 0 };
                ImVec2 ts = tf->CalcTextSizeA(tsize, FLT_MAX, 0.f, buf);
                dl->AddText(tf, tsize, ImVec2(x, y), gold, buf);
                x += ts.x + spacing;
            }
            ImGui::Dummy(ImVec2(0, tsize + 4.f * ui));
            const char* sub = kq9e::tr("First-Time Sanctuary Setup \xe2\x80\x94 Native Static Recompilation");
            float sw = ImGui::CalcTextSize(sub).x;
            if (sw > ImGui::GetContentRegionAvail().x) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                ImGui::PushTextWrapPos(0.f);
                ImGui::TextWrapped("%s", sub);
                record_setup_text("subtitle");
                ImGui::PopTextWrapPos();
                ImGui::PopStyleColor();
            } else {
                ImGui::SetCursorPosX((ImGui::GetWindowWidth() - sw) * 0.5f);
                ImGui::TextDisabled("%s", sub);
                record_setup_text("subtitle");
            }
            ImVec2 rp = ImGui::GetCursorScreenPos();
            kq9e::draw_four_colour_rule(dl, ImVec2(ImGui::GetWindowPos().x, rp.y + 2.f * ui), ImGui::GetWindowWidth(), 2.f * ui);
            ImGui::Dummy(ImVec2(0, 6.f * ui));
        }
        if (running) {
            // 4-stage jewel stepper driven by progress thresholds.
            {
                int stage = 0;
                if (progress >= 0.97f) stage = 3;
                else if (progress >= 0.26f) stage = 2;
                else if (progress >= 0.08f) stage = 1;
                const char* labels[4] = {kq9e::tr("Verify"), kq9e::tr("Translate"), kq9e::tr("Compile"), kq9e::tr("Link")};
                const float pill_gap = ImGui::GetStyle().ItemSpacing.x;
                const float pill_w = (ImGui::GetContentRegionAvail().x - pill_gap * 3.f) / 4.f;
                for (int i = 0; i < 4; i++) {
                    const bool done = i < stage;
                    const bool active = i == stage;
                    ImVec4 bg, border, txt;
                    if (active) { bg = ImVec4(0x1C / 255.f, 0x24 / 255.f, 0x32 / 255.f, 1.f); border = ImVec4(0xE0 / 255.f, 0xC0 / 255.f, 0x68 / 255.f, 1.f); txt = ImVec4(0xE2 / 255.f, 0xC1 / 255.f, 0x63 / 255.f, 1.f); }
                    else if (done) { bg = ImVec4(0x15 / 255.f, 0x1A / 255.f, 0x24 / 255.f, 1.f); border = ImVec4(0x26 / 255.f, 0x2C / 255.f, 0x3A / 255.f, 1.f); txt = ImVec4(0xBF / 255.f, 0xE6 / 255.f, 0xC8 / 255.f, 1.f); }
                    else { bg = ImVec4(0x15 / 255.f, 0x1A / 255.f, 0x24 / 255.f, 1.f); border = ImVec4(0x26 / 255.f, 0x2C / 255.f, 0x3A / 255.f, 1.f); txt = ImVec4(0x93 / 255.f, 0x8D / 255.f, 0x7A / 255.f, 1.f); }
                    if (!active && !done) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.55f);
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, bg);
                    ImGui::PushStyleColor(ImGuiCol_Border, border);
                    ImGui::PushStyleColor(ImGuiCol_Text, txt);
                    if (ImGui::BeginChild(("##pill" + std::to_string(i)).c_str(), ImVec2(pill_w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                        ImDrawList* pdl = ImGui::GetWindowDrawList();
                        ImVec2 pp = ImGui::GetCursorScreenPos();
                        const float content_w = ImGui::GetContentRegionAvail().x;
                        float cxp = pp.x + content_w * 0.5f;
                        float cyp = pp.y + 6.f * ui;
                        static const unsigned char sc_r[4] = { 0x38, 0xCF, 0x3C, 0x8C };
                        static const unsigned char sc_g[4] = { 0xA8, 0x44, 0x78, 0x52 };
                        static const unsigned char sc_b[4] = { 0x56, 0x3C, 0xD0, 0xC4 };
                        const int sc_a = (done || active) ? 255 : 90;
                        ImU32 gcol = IM_COL32(sc_r[i], sc_g[i], sc_b[i], sc_a);
                        kq9e::draw_gem(pdl, ImVec2(cxp, cyp), 5.f * ui, gcol);
                        ImGui::Dummy(ImVec2(0, 12.f * ui));
                        float lw = ImGui::CalcTextSize(labels[i]).x;
                        if (lw <= pill_w - 4.f) {
                            ImGui::SetCursorPosX((pill_w - lw) * 0.5f);
                        ImGui::TextUnformatted(labels[i]);
                        record_setup_text(labels[i]);
                        } else {
                            ImGui::PushTextWrapPos(0.f);
                            ImGui::TextWrapped("%s", labels[i]);
                            record_setup_text(labels[i]);
                            ImGui::PopTextWrapPos();
                        }
                        const char* st = done ? "Done" : active ? "Active" : "Pending";
                        float sw2 = ImGui::CalcTextSize(st).x;
                        if (sw2 <= pill_w - 4.f) {
                            ImGui::SetCursorPosX((pill_w - sw2) * 0.5f);
                            ImGui::TextDisabled("%s", st);
                            record_setup_text(st);
                        } else {
                            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                            ImGui::PushTextWrapPos(0.f);
                            ImGui::TextWrapped("%s", st);
                            record_setup_text(st);
                            ImGui::PopTextWrapPos();
                            ImGui::PopStyleColor();
                        }
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleColor(3);
                    if (!active && !done) ImGui::PopStyleVar();
                    if (i < 3) ImGui::SameLine();
                }
                ImGui::Spacing();
            }
            // Progress panel.
                ImGui::PushStyleColor(ImGuiCol_ChildBg, console_setup ? ImVec4(0x18/255.f,0x2A/255.f,0x1D/255.f,1.f) : ImVec4(0x12 / 255.f, 0x16 / 255.f, 0x1F / 255.f, 1.f));
                ImGui::PushStyleColor(ImGuiCol_Border, console_setup ? ImVec4(0xD8/255.f,0xBC/255.f,0x63/255.f,1.f) : ImVec4(0x4A / 255.f, 0x41 / 255.f, 0x2A / 255.f, 1.f));
            if (ImGui::BeginChild("##prog", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                ImGui::TextWrapped("%s", step.empty() ? kq9e::tr("Starting...") : step.c_str());
                record_setup_text("progress step");
                char obuf[16];
                std::snprintf(obuf, sizeof obuf, "%d%%", int(progress * 100.f + 0.5f));
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0x38 / 255.f, 0xA8 / 255.f, 0x56 / 255.f, 1.f));
                ImGui::ProgressBar(progress, ImVec2(-1, em * 1.2f), obuf);
                ImGui::PopStyleColor();
                ImGui::TextDisabled("%s", kq9e::tr("This takes a minute or two."));
                record_setup_text("progress hint");
            }
            ImGui::EndChild();
            ImGui::PopStyleColor(2);
            ImGui::Spacing();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", kq9e::tr("Building native game module from your ROM dump."));
            record_setup_text("building hint");
            float cancel_w = ImGui::CalcTextSize("Cancel").x + ImGui::GetStyle().FramePadding.x * 2.f;
            ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x -
                            ImGui::GetStyle().ScrollbarSize - cancel_w);
            if (ImGui::Button(kq9e::tr("Cancel")) && running) stop();
        } else {
            // Amber reason box.
            if (!reason.empty()) {
                ImGui::PushStyleColor(ImGuiCol_ChildBg, console_setup ? ImVec4(0x3A/255.f,0x32/255.f,0x1B/255.f,1.f) : ImVec4(0x24 / 255.f, 0x1E / 255.f, 0x14 / 255.f, 1.f));
                ImGui::PushStyleColor(ImGuiCol_Border, console_setup ? ImVec4(0xD8/255.f,0xBC/255.f,0x63/255.f,1.f) : ImVec4(0xB8 / 255.f, 0x96 / 255.f, 0x44 / 255.f, 1.f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0xF2 / 255.f, 0xC9 / 255.f, 0x73 / 255.f, 1.f));
                if (ImGui::BeginChild("##reason", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                    ImGui::TextWrapped("%s", reason.c_str());
                    record_setup_text("reason");
                }
                ImGui::EndChild();
                ImGui::PopStyleColor(3);
            }
            const std::string upload_url = !dev ? kq9e::rom_server_url() : std::string{};
            if (!upload_url.empty()) {
                ImGui::PushStyleColor(ImGuiCol_ChildBg, console_setup ? ImVec4(0x17/255.f,0x32/255.f,0x2B/255.f,1.f) : ImVec4(0x14 / 255.f, 0x1E / 255.f, 0x24 / 255.f, 1.f));
                ImGui::PushStyleColor(ImGuiCol_Border, console_setup ? ImVec4(0x69/255.f,0xB8/255.f,0xA8/255.f,1.f) : ImVec4(0x48 / 255.f, 0x88 / 255.f, 0x9A / 255.f, 1.f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0xA8 / 255.f, 0xD8 / 255.f, 0xE8 / 255.f, 1.f));
                if (ImGui::BeginChild("##rom-upload", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                    ImGui::TextUnformatted(kq9e::tr("Send your game ROM from a browser"));
                    ImGui::Text("%s/", upload_url.c_str());
                    ImGui::TextWrapped("%s", kq9e::tr("Open it on a PC or phone on the same network, upload the ROM (.nds, .srl, .dsi, .cia); it is picked up here automatically."));
                    ImGui::Text(kq9e::tr("Log: %s/log"), upload_url.c_str());
                }
                ImGui::EndChild();
                ImGui::PopStyleColor(3);
            }
            // Red error box.
            if (!error.empty()) {
                ImGui::PushStyleColor(ImGuiCol_ChildBg, console_setup ? ImVec4(0x3A/255.f,0x19/255.f,0x1B/255.f,1.f) : ImVec4(0x26 / 255.f, 0x15 / 255.f, 0x18 / 255.f, 1.f));
                ImGui::PushStyleColor(ImGuiCol_Border, console_setup ? ImVec4(0xE0/255.f,0x62/255.f,0x58/255.f,1.f) : ImVec4(0xCF / 255.f, 0x44 / 255.f, 0x3C / 255.f, 1.f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0xF2 / 255.f, 0x73 / 255.f, 0x73 / 255.f, 1.f));
                if (ImGui::BeginChild("##error", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                    ImGui::PushTextWrapPos(0);
                    ImGui::TextWrapped("%s", error.c_str());
                    record_setup_text("error");
                    ImGui::PopTextWrapPos();
                }
                ImGui::EndChild();
                ImGui::PopStyleColor(3);
            }
            ImGui::Spacing();
            // One-Time Native Build section.
            kq9e::begin_section(kq9e::tr("One-Time Native Build"));
            ImGui::TextWrapped("%s", kq9e::tr("Give the program your Four Swords Anniversary Edition USA (KQ9E) or Europe (KQ9V) DSiWare ROM, once. It is checked, copied next to the program and turned into the game on this PC."));
            record_setup_text("build instructions");
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
            ImGui::PushTextWrapPos(0.f);
            ImGui::TextWrapped("%s", kq9e::tr("No game data or Nintendo assets ship with Four Swords Recomp - your own legally dumped ROM builds the game locally."));
            record_setup_text("legal note");
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            ImGui::Spacing();
            // Spec readout (monospace, label + value columns).
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0x0E / 255.f, 0x12 / 255.f, 0x19 / 255.f, 1.f));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0x2A / 255.f, 0x30 / 255.f, 0x40 / 255.f, 1.f));
            if (ImGui::BeginChild("##spec", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                ImGui::PushFont(kq9e::font_mono_small());
                float widest_value = 0.f;
                for (const char* value : {
                         "Four Swords Anniversary Edition (USA or Europe, DSiWare)",
                         "USA KQ9E - 14,496,768 B; Europe KQ9V - 14,848,000 B",
                         "USA 8d77ab26...539ee0d6; Europe aca4b2fd...dea4600"})
                    widest_value = std::max(widest_value, ImGui::CalcTextSize(value).x);
                const float label_w = 118.f * ui;
                const float table_padding = ImGui::GetStyle().CellPadding.x * 2.f;
                const bool compact_spec = ImGui::GetContentRegionAvail().x < label_w + widest_value + table_padding;
                auto specrow = [&](const char* key, const char* val) {
                    if (compact_spec) {
                        ImGui::TextColored(ImVec4(0xE2 / 255.f, 0xC1 / 255.f, 0x63 / 255.f, 1.f), "%s", key);
                        record_setup_text(key);
                        ImGui::PushTextWrapPos(0.f);
                        ImGui::TextWrapped("%s", val);
                        record_setup_text(val);
                        ImGui::PopTextWrapPos();
                        ImGui::Spacing();
                    } else {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextColored(ImVec4(0xE2 / 255.f, 0xC1 / 255.f, 0x63 / 255.f, 1.f), "%s", key);
                        record_setup_text(key);
                        ImGui::TableSetColumnIndex(1);
                        ImGui::TextWrapped("%s", val);
                        record_setup_text(val);
                    }
                };
                if (compact_spec) {
                    specrow("Expected Dump :", "Four Swords Anniversary Edition (USA or Europe, DSiWare)");
                    specrow("Game Codes    :", "USA KQ9E - 14,496,768 B; Europe KQ9V - 14,848,000 B");
                    specrow("Identity SHA-1:", "USA 8d77ab26...539ee0d6; Europe aca4b2fd...dea4600");
                } else if (ImGui::BeginTable("##spectable", 2, ImGuiTableFlags_SizingFixedFit)) {
                    ImGui::TableSetupColumn("key", ImGuiTableColumnFlags_WidthFixed, label_w);
                    ImGui::TableSetupColumn("val", ImGuiTableColumnFlags_WidthStretch);
                    specrow("Expected Dump :", "Four Swords Anniversary Edition (USA or Europe, DSiWare)");
                    specrow("Game Codes    :", "USA KQ9E - 14,496,768 B; Europe KQ9V - 14,848,000 B");
                    specrow("Identity SHA-1:", "USA 8d77ab26...539ee0d6; Europe aca4b2fd...dea4600");
                    ImGui::EndTable();
                }
                ImGui::PopFont();
            }
            ImGui::EndChild();
            ImGui::PopStyleColor(2);
            kq9e::end_section();
            ImGui::Spacing();
            // Primary action zone (drop frame / confirm).
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0x13 / 255.f, 0x18 / 255.f, 0x21 / 255.f, 1.f));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0x4A / 255.f, 0x41 / 255.f, 0x2A / 255.f, 1.f));
            if (ImGui::BeginChild("##drop", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                if (pending_region) {
                    ImGui::TextColored(ImVec4(0xE2 / 255.f, 0xC1 / 255.f, 0x63 / 255.f, 1.f), "%s", kq9e::tr("Ready to build"));
                    record_setup_text("ready to build");
                    ImGui::Spacing();
                    ImGui::TextWrapped(kq9e::tr("Detected: Four Swords Anniversary Edition (%s)"), pending_region->name);
                    record_setup_text("detected rom");
                    ImGui::Spacing();
                    if (first_setup_frame) ImGui::SetKeyboardFocusHere();
                    const auto languages = kq9e::languages_for_region(*pending_region);
                    if (game_language_combo(app.settings.language, languages)) app.settings_changed();
                    record_setup_text("language");
                    ImGui::Spacing();
                    if (kq9e::primary_button(kq9e::tr("Build"), ImVec2(-1, em * 2.4f))) start(pending_rom);
                    record_setup_text("build");
                    if (ImGui::Button(kq9e::tr("Choose another file"), ImVec2(-1, 0))) {
                        pending_rom.clear();
                        pending_region = nullptr;
                        std::lock_guard<std::mutex> l(sh.m);
                        sh.error.clear();
                        sh.region_code.clear();
                    }
                    record_setup_text("choose another file");
                } else {
                    if (first_setup_frame) ImGui::SetKeyboardFocusHere();
                    const kq9e::RomRegion* detected_region = kq9e::region_for_game_code(region_code);
                    const auto languages = detected_region ? kq9e::languages_for_region(*detected_region)
                                                           : std::span<const kq9e::GameLanguage>(kq9e::kAllGameLanguages);
                    if (game_language_combo(app.settings.language, languages)) app.settings_changed();
                    record_setup_text("language");
                    if (detected_region) {
                        const auto resolved = kq9e::resolve_language(*detected_region, app.settings.language);
                        if (resolved.fell_back)
                            ImGui::TextDisabled(kq9e::tr("This dump has no %s; the game will start in English."),
                                                kq9e::game_language_name(app.settings.language));
                    }
                    ImGui::Spacing();
                    ImVec2 btn_pos = ImGui::GetCursorScreenPos();
                    if (kq9e::primary_button(kq9e::tr("Choose ROM..."), ImVec2(-1, em * 2.4f))) pick();
                    record_setup_text("choose ROM");
                    ImDrawList* bdl = ImGui::GetWindowDrawList();
                    kq9e::draw_gem(bdl, ImVec2(btn_pos.x + 12.f * ui, btn_pos.y + em * 1.2f), 4.f * ui, IM_COL32(0xE0, 0xC0, 0x68, 255));
                    {
                        const char* hint = kq9e::tr("Or drag a ROM or CIA file (.nds, .srl, .dsi, .cia) onto this window.");
                        float hw = ImGui::CalcTextSize(hint).x;
                        float avail = ImGui::GetContentRegionAvail().x;
                        if (hw <= avail) {
                            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - hw) * 0.5f);
                            ImGui::TextDisabled("%s", hint);
                            record_setup_text("drop hint");
                        } else {
                            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                            ImGui::PushTextWrapPos(0.f);
                            ImGui::TextWrapped("%s", hint);
                            record_setup_text("drop hint");
                            ImGui::PopTextWrapPos();
                            ImGui::PopStyleColor();
                        }
                    }
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor(2);
            ImGui::Spacing();
            // Footer row.
            ImGui::AlignTextToFramePadding();
            const char* output_line = "Output: game/kq9e_game.dll + game/rom.nds";
            const float quit_w = ImGui::CalcTextSize(kq9e::tr("Quit")).x + ImGui::GetStyle().FramePadding.x * 2.f;
            const float footer_avail = ImGui::GetContentRegionAvail().x;
            const bool stack_footer = footer_avail < ImGui::CalcTextSize(output_line).x + quit_w + ImGui::GetStyle().ItemSpacing.x;
            if (stack_footer) {
                ImGui::PushTextWrapPos(0.f);
                ImGui::TextWrapped("%s", output_line);
                record_setup_text("output path");
                ImGui::PopTextWrapPos();
            } else {
                ImGui::TextDisabled("%s", output_line);
                record_setup_text("output path");
                ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - quit_w);
            }
            if (ImGui::Button(kq9e::tr("Quit"))) {
                if (running) {
                    quit_requested = true;
                    stop();
                } else {
                ImGui::EndChild();
                ImGui::End();
                ImGui::PopStyleColor();
                if (console_setup) {
                    ImGui::PopStyleVar(2);
                    ImGui::PopStyleColor(14);
                }
                ImGui::EndFrame();
                return false;
                }
            }
        }
        // Corner brackets.
        {
            ImVec2 wpos = ImGui::GetWindowPos();
            ImVec2 wsz = ImGui::GetWindowSize();
            kq9e::draw_corner_brackets(dl, wpos, ImVec2(wpos.x + wsz.x, wpos.y + wsz.y));
        }
        record_setup_text("Quit");
        if (std::getenv("KQ9E_UI_SHOT")) {
            std::ofstream report(std::string(std::getenv("KQ9E_UI_SHOT")) + ".layout.txt");
            int overlaps = 0;
            int text_outside_content = 0;
            int outside_safe = 0;
            const float safe_x0 = vp->Pos.x + vp->Size.x * 0.05f;
            const float safe_y0 = vp->Pos.y + vp->Size.y * 0.05f;
            const float safe_x1 = vp->Pos.x + vp->Size.x * 0.95f;
            const float safe_y1 = vp->Pos.y + vp->Size.y * 0.95f;
            for (size_t i = 0; i < g_debug_items.size(); ++i) {
                const auto& a = g_debug_items[i].second;
                if (a.min.x < g_debug_content.min.x || a.max.x > g_debug_content.max.x)
                    ++text_outside_content;
                if (a.min.x < safe_x0 || a.min.y < safe_y0 || a.max.x > safe_x1 || a.max.y > safe_y1)
                    ++outside_safe;
                for (size_t j = i + 1; j < g_debug_items.size(); ++j) {
                    const auto& b = g_debug_items[j].second;
                    if (a.min.x < b.max.x && a.max.x > b.min.x &&
                        a.min.y < b.max.y && a.max.y > b.min.y)
                        ++overlaps;
                }
            }
            report << "scene=" << scene << " items=" << g_debug_items.size() << "\n"
                   << "OVERLAP_COUNT=" << overlaps << "\n"
                   << "text_outside_content=" << text_outside_content << "\n"
                   << "outside_safe=" << outside_safe << "\n";
            if (console_setup) {
                const float rs = std::max(0.25f, std::min(vp->Size.x / 1280.f, vp->Size.y / 800.f));
                const float r_hint_bottom_offset = std::max(24.f * rs, vp->Size.y * 0.05f);
                const float r_hint_line = vp->Pos.y + vp->Size.y - r_hint_bottom_offset - 39.f * rs;
                const float r_panel_bottom = vp->Pos.y + vp->Size.y * 0.5f + panel_h * 0.5f;
                report << "panel_bottom=" << r_panel_bottom << "\n"
                       << "hint_line=" << r_hint_line << "\n";
            }
        }
        ImGui::EndChild();
        if (console_setup) {
            const float scale=std::max(.25f,std::min(vp->Size.x/1280.f,vp->Size.y/800.f));
            kq9e::console_ui::draw_setup_hints(ImGui::GetForegroundDrawList(),vp->Pos,vp->Size,scale,running);
        }
        ImGui::End();
        ImGui::PopStyleColor();
        if (console_setup) {
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(14);
        }
        ImGui::Render();
        SDL_SetRenderDrawColor(app.renderer, console_setup ? 16 : 14, console_setup ? 41 : 19,
                               console_setup ? 27 : 27, 255);
        SDL_RenderClear(app.renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), app.renderer);
        SDL_RenderPresent(app.renderer);
        SDL_Delay(16);
        if (dev) { if (++dev_frame_count >= 5) return true; }
    }
}

#ifdef _WIN32
// Return argc/argv as UTF-8 strings parsed from the Windows command line.
std::vector<std::string> utf8_arguments() {
    std::vector<std::string> out;
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (!wargv) return out;
    out.reserve(wargc);
    for (int i = 0; i < wargc; i++) {
        const int len = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s;
        if (len > 1) {
            s.resize(size_t(len));
            const int written = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, s.data(), len, nullptr, nullptr);
            if (written > 0) s.resize(size_t(written - 1)); else s.clear();
        }
        out.push_back(std::move(s));
    }
    LocalFree(wargv);
    return out;
}
#endif

int run_prepare_mode(App& app, const fs::path& install_dir, const fs::path& data_dir,
                     const fs::path& game_path, std::optional<uint8_t> requested_language) {
    std::mutex print_mutex;
    auto progress_line = [&](const std::string& text) {
        std::lock_guard<std::mutex> l(print_mutex);
        setup_output(false, text);
    };
    const auto cb_progress = [&](float f, const std::string& step) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%g", (double)f);
        progress_line(std::string("progress ") + buf + " " + step);
    };
    const auto cb_log = [&](const std::string& line) {
        std::lock_guard<std::mutex> l(print_mutex);
        setup_output(false, line);
    };

    if (!game_path.empty()) {
        const kq9e::setup::RomInfo info = kq9e::setup::inspect_rom(game_path);
        if (!info.ok) {
            setup_output(false, "wrong-input game " + info.error);
            return 1;
        }
        const kq9e::setup::Status st = kq9e::setup::check(data_dir);
        if (st.ready && st.region == info.region->name && st.rom_plain_sha1 == info.plain_sha1) {
            setup_output(false, "progress 1 Already built");
            return 0;
        }
        app.settings.language = kq9e::resolve_language(
            *info.region, requested_language.value_or(app.settings.language)).id;
        if (!kq9e::save_settings(app.settings_path, app.settings)) {
            setup_output(false, "Cannot save the selected language to settings.ini.");
            return 1;
        }
    } else {
        const kq9e::setup::Status st = kq9e::setup::check(data_dir);
        if (st.ready) {
            setup_output(false, "progress 1 Already built");
            return 0;
        }
        if (!st.rom_kept) {
            setup_output(false, "Missing: your copy of the game. Pick it again on the game's page.");
            return 1;
        }
    }

    kq9e::setup::Callbacks cb;
    cb.progress = cb_progress;
    cb.log = cb_log;
    const std::string err = kq9e::setup::run(install_dir, data_dir, game_path, cb);
    if (!err.empty()) {
        setup_output(false, err);
        return 1;
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    std::vector<std::string> utf8_args = utf8_arguments();
    std::vector<char*> utf8_ptrs;
    if (!utf8_args.empty()) {
        utf8_ptrs.reserve(utf8_args.size());
        for (auto& s : utf8_args) utf8_ptrs.push_back(s.data());
        argc = (int)utf8_ptrs.size();
        argv = utf8_ptrs.data();
    }
#endif
    const char* base_c = SDL_GetBasePath();
    const fs::path base = base_c ? kq9e::path_from_utf8(base_c) : fs::current_path();
    bool setup_only = false, setup_and_run = false, prepare_mode = false;
    kq9e::setup::ModuleTarget setup_target = kq9e::setup::ModuleTarget::Native;
    std::optional<uint8_t> requested_setup_language;
    fs::path setup_rom_arg, cli_rom_arg, cli_mods_dir, game_arg;
    bool has_cli_mods_dir = false;
    fs::path cli_data;
    bool has_cli_data = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--setup-only") || !std::strcmp(argv[i], "--setup-and-run")) {
            setup_only = !std::strcmp(argv[i], "--setup-only");
            setup_and_run = !setup_only;
            if (i + 1 < argc) setup_rom_arg = kq9e::path_from_utf8(argv[++i]);
        } else if (!std::strcmp(argv[i], "--language") && i + 1 < argc) {
            char* end = nullptr;
            const long id = std::strtol(argv[++i], &end, 10);
            if (end != argv[i] && *end == '\0' && id >= 1 && id <= 5)
                requested_setup_language = uint8_t(id);
        } else if (!std::strcmp(argv[i], "--target") && i + 1 < argc) {
            const char* target = argv[++i];
            if (!std::strcmp(target, "windows")) setup_target = kq9e::setup::ModuleTarget::Native;
            else if (!std::strcmp(target, "ps5")) setup_target = kq9e::setup::ModuleTarget::ElfPs5;
            else {
                setup_output(true, std::string("Unknown setup target: ") + target + " (expected windows or ps5).");
                return 1;
            }
        } else if (!std::strcmp(argv[i], "--prepare")) {
            prepare_mode = true;
        } else if (!std::strcmp(argv[i], "--game") || !std::strncmp(argv[i], "--game=", 7)) {
            if (argv[i][6] == '=') {
                const fs::path v = kq9e::path_from_utf8(argv[i] + 7);
                if (!v.empty()) game_arg = v;
            } else if (i + 1 < argc) {
                const fs::path v = kq9e::path_from_utf8(argv[++i]);
                if (!v.empty()) game_arg = v;
            }
        } else if (!std::strcmp(argv[i], "--mods-dir") || !std::strcmp(argv[i], "--mods")) {
            if (i + 1 < argc) {
                cli_mods_dir = kq9e::path_from_utf8(argv[++i]);
                has_cli_mods_dir = true;
            }
        } else if (!std::strcmp(argv[i], "--data") || !std::strncmp(argv[i], "--data=", 7)) {
            if (argv[i][6] == '=') {
                const fs::path v = kq9e::path_from_utf8(argv[i] + 7);
                if (!v.empty()) { cli_data = v; has_cli_data = true; }
            } else if (i + 1 < argc) {
                const fs::path v = kq9e::path_from_utf8(argv[++i]);
                if (!v.empty()) { cli_data = v; has_cli_data = true; }
            }
        } else if (cli_rom_arg.empty() && argv[i][0] != '-') {
            cli_rom_arg = kq9e::path_from_utf8(argv[i]);
        }
    }
    if (prepare_mode && (setup_only || setup_and_run)) {
        setup_output(true, "--prepare cannot be combined with --setup-only or --setup-and-run.");
        return 1;
    }
    if (prepare_mode && setup_target != kq9e::setup::ModuleTarget::Native) {
        setup_output(true, "--target ps5 cannot be used with --prepare.");
        return 1;
    }
    if (prepare_mode && game_arg.empty() && !cli_rom_arg.empty()) game_arg = cli_rom_arg;
    const char* rl_data = std::getenv("RECOMPLAUNCHER_DATA");
    const fs::path data_dir = kq9e::resolve_data_dir(base, has_cli_data ? &cli_data : nullptr, rl_data ? rl_data : "");
    { std::error_code data_ec; fs::create_directories(data_dir, data_ec); fs::create_directories(data_dir / "mods", data_ec); }
#ifdef __PROSPERO__
    install_crash_diagnostics(data_dir);
    install_exit_marker(data_dir);
    redirect_stderr_to_file(data_dir);
    std::set_terminate([] {
        std::string msg;
        try {
            std::rethrow_exception(std::current_exception());
        } catch (const std::exception& e) {
            msg = std::string("std::terminate: ") + e.what() + "\n";
        } catch (...) {
            msg = "std::terminate: unknown exception\n";
        }
        if (msg.empty()) msg = "std::terminate\n";
        (void)!::write(STDERR_FILENO, msg.c_str(), msg.size());
        ::abort();
    });
    [[maybe_unused]] MainExitMarker main_exit_marker;
#endif
    struct RomServerShutdown {
        ~RomServerShutdown() { kq9e::rom_server_stop(); }
    } rom_server_shutdown;
    kq9e::rom_server_start(kq9e::path_to_utf8(data_dir));
    const kq9e::AppPaths app_paths_ = kq9e::app_paths(data_dir);
    const fs::path module_path = app_paths_.module, rom_path = app_paths_.rom;
#ifdef _WIN32
    if (setup_only || setup_and_run) {
        if (!AttachConsole(ATTACH_PARENT_PROCESS) && GetLastError() != ERROR_ACCESS_DENIED)
            AllocConsole();
    }
#endif
    if ((setup_only || setup_and_run) && setup_rom_arg.empty() && !game_arg.empty()) setup_rom_arg = game_arg;
    if ((setup_only || setup_and_run) && setup_rom_arg.empty()) {
        setup_output(true, "usage: FourSwordsRecomp --setup-only <rom.nds|rom.cia> [--language <id>] [--target windows|ps5] [--data <dir>]\n       FourSwordsRecomp --prepare [--game=<path>] [--data <dir>]");
        return 1;
    }
    if (setup_and_run && setup_target == kq9e::setup::ModuleTarget::ElfPs5) {
        setup_output(true, "--target ps5 cannot be combined with --setup-and-run.");
        return 1;
    }

    App app;
    app.base = base;
    app.data_dir = data_dir;
    app.settings_path = app_paths_.settings;
#ifdef _WIN32
    const unsigned long log_pid = GetCurrentProcessId();
#else
    const long log_pid = (long)getpid();
#endif
    const fs::path log_dir = data_dir / "logs";
    if (!prepare_mode) {
        std::error_code log_ec;
        fs::create_directories(log_dir, log_ec);
        const std::string current_log_name = "log-" + std::to_string(log_pid) + ".log";
        app.log_file.open(log_dir / current_log_name, std::ios::trunc);
        prune_logs(log_dir, current_log_name);
        cap_existing_fatal_log(log_dir);
        {
            std::string startup = std::string("Four Swords Recomp ") + KQ9E_VERSION_STRING + " started";
            if (KQ9E_GIT_COMMIT[0] != '\0') {
                startup += " (commit ";
                startup += KQ9E_GIT_COMMIT;
                startup += ")";
            }
            app.log(startup);
        }
    }
    // Through App::log so netplay lines and runtime diagnostics share one lock on the same file.
    kq9e::net::set_net_log_sink([&app](const std::string& line) noexcept {
        try {
            app.log(line);
        } catch (...) {
        }
    });
    kq9e::ra::set_logger([&app](const std::string& line) {
        try { app.log(line); } catch (...) {}
    });
    app.save_path = app_paths_.save;
    app.backup_dir = data_dir / "saves" / "backups";
    const bool settings_existed = fs::exists(app.settings_path);
    app.settings = kq9e::load_settings(app.settings_path, preferred_ui_language());
    kq9e::set_ui_language(app.settings.language);
    if (const auto console_env = kq9e::parse_console_ui_env(std::getenv("KQ9E_CONSOLE_UI"))) {
        app.settings.console_ui = *console_env;
        if (!settings_existed && *console_env && app.settings.layout == kq9e::Layout::Stacked) {
            app.settings.layout = kq9e::Layout::Single;
            app.settings.swap_screens = false;
        }
        if (!kq9e::save_settings(app.settings_path, app.settings)) app.log("console UI: could not persist KQ9E_CONSOLE_UI");
        app.log(std::string("console UI set from KQ9E_CONSOLE_UI: ") + (*console_env ? "on" : "off"));
    } else if (!settings_existed && app.settings.console_ui && app.settings.layout == kq9e::Layout::Stacked) {
        app.settings.layout = kq9e::Layout::Single;
        app.settings.swap_screens = false;
        if (!kq9e::save_settings(app.settings_path, app.settings))
            app.log("console UI: could not save the default single-screen layout");
    }
    app.console_home = app.settings.console_ui;
    if (!fs::exists(app.settings_path)) kq9e::save_settings(app.settings_path, app.settings);
    if (prepare_mode) return run_prepare_mode(app, base, data_dir, game_arg, requested_setup_language);
    if (setup_only || setup_and_run) {
        const kq9e::setup::RomInfo info = kq9e::setup::inspect_rom(setup_rom_arg);
        if (!info.ok) {
            setup_output(true, info.error);
            return 1;
        }
        app.settings.language = kq9e::resolve_language(
            *info.region, requested_setup_language.value_or(app.settings.language)).id;
        if (!kq9e::save_settings(app.settings_path, app.settings)) {
            setup_output(true, "Cannot save the selected language to settings.ini.");
            return 1;
        }
        kq9e::setup::Callbacks cb;
        cb.progress = [](float, const std::string& step) { setup_output(false, step); };
        cb.log = [](const std::string& line) { setup_output(false, line); };
        const std::string error = kq9e::setup::run(base, data_dir, setup_rom_arg, cb, setup_target);
        if (!error.empty()) {
            setup_output(true, error);
            return 1;
        }
        if (setup_target == kq9e::setup::ModuleTarget::ElfPs5)
            setup_output(false, "PS5 module written to " + kq9e::path_to_utf8(data_dir / "ps5" / "game") + " (kq9e_game.elf)");
        if (setup_only) return 0;
    }
    // Screenshots and tests pick the interface language. Applied after the start-up saves above and
    // before anything is drawn (the setup screen included), so it never reaches settings.ini.
    if (const auto language_env = kq9e::parse_ui_language_env(std::getenv("KQ9E_UI_LANGUAGE"))) {
        app.settings.language = *language_env;
        kq9e::set_ui_language(app.settings.language);
    }
    if (!app.init()) return 1;
    app.apply_settings();

    const bool ui_shot_mode = (std::getenv("KQ9E_UI_SCENE") != nullptr) && (std::getenv("KQ9E_UI_SHOT") != nullptr);
    kq9e::setup::Status setup_status;
    if (!ui_shot_mode) {
    // The unattended option intentionally performs setup without the interactive confirmation state.
    if (setup_and_run) cli_rom_arg.clear();
    if (cli_rom_arg.empty() && !game_arg.empty()) cli_rom_arg = game_arg;
    // A ROM path on the command line (or dropped on the program) sets the game up without asking.
    setup_status = kq9e::setup::check(data_dir);
    if (!setup_status.ready) {
        const auto& st = setup_status;
        const fs::path initial_rom = cli_rom_arg;
        if (!setup_screen(app, base, st.reason, st.rom_kept, initial_rom)) {
            app.shutdown();
            return 0;
        }
        setup_status = kq9e::setup::check(data_dir);
    }
    app.enumerate_gamepads();
    }
    if (ui_shot_mode) {
        std::string scene = std::getenv("KQ9E_UI_SCENE");
        std::string shot = std::getenv("KQ9E_UI_SHOT");
        app.run_ui_shot(scene, shot);
        app.shutdown();
        return 0;
    }
    std::vector<uint8_t> rom = read_file(rom_path);
    if (const kq9e::RomRegion* region = kq9e::find_rom_region(rom.data(), rom.size())) {
        app.game_region = region;
        app.boot_language = kq9e::resolve_language(*region, app.settings.language).id;
        if (app.settings.language != app.boot_language) {
            app.settings.language = app.boot_language;
            app.settings_changed();
        }
    } else {
        app.boot_language = 1;
    }
    // [MODS] Scan base/mods (or --mods-dir / KQ9E_MODS_DIR), apply NitroFS overrides, and share mod hash with netplay.
    app.mods_dir = kq9e::mods::resolve_mods_dir(has_cli_mods_dir ? &cli_mods_dir : nullptr, data_dir / "mods");
    kq9e::mods::ModSet mod_set = kq9e::mods::scan_mods(app.mods_dir);
    app.mod_ui_set = kq9e::mods::scan_mods(app.mods_dir, true);
    {
        std::string mod_err;
        if (!kq9e::mods::apply_mods(rom, mod_set, &mod_err)) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kTitle, (std::string(kq9e::tr("Could not apply mods: ")) + mod_err).c_str(),
                                     app.window);
            app.shutdown();
            return 1;
        }
        kq9e::net::set_game_region(rom.size() >= 0x10 ? reinterpret_cast<const char*>(rom.data() + 0x0C) : "");
        kq9e::net::set_mod_info(mod_set.hash, mod_set.summary);
    }
    ntr::GameCode code;
    if (!kq9e::load_module(module_path, data_dir, code, rom.size() >= 0x10 ? reinterpret_cast<const char*>(rom.data() + 0x0C) : "")) {
        app.fail(kq9e::tr("the recompiled game could not be loaded (delete the game folder to run setup again)"));
        return 1;
    }
    app.backup_save("start");
    ntr::RuntimeOptions options;
    options.language = app.boot_language;
    options.expected_rom_sha1 = setup_status.rom_plain_sha1;
    options.music_volume = app.settings.music_volume;
    options.sfx_volume = app.settings.sfx_volume;
    options.low_health_volume = app.settings.low_health_volume;
    options.diag_dir = kq9e::path_to_utf8(log_dir);  // ntr-fatal.log beside log-<pid>.log, not in the working directory
    options.ds_wifi_timer = false;  // the game's wireless play is hooked at the WM level: the DS Wi-Fi chip is never used
    options.video.renderer = (std::getenv("NTR_RENDERER") && std::string(std::getenv("NTR_RENDERER")) == "melonds")
                                 ? ntr::Renderer::Software
                                 : ntr::Renderer::Native2D;  // a 2D-only game (falls back to melonDS's if needed)
    options.save_data = read_file(app.save_path);
    int rc;
    {
        std::unique_ptr<ntr::Runtime> rt;
        try {
            rt = ntr::Runtime::create(std::move(rom), code, app, std::move(options));
        } catch (const std::exception& e) {
            app.fail((std::string("The game module does not match this ROM or runtime. Please run Setup again: ") +
                      e.what()).c_str());
            app.shutdown();
            return 1;
        }
        app.rt = rt.get();
        kq9e::net::rollback_attach(rt.get());
        kq9e::net::set_rollback(false);
        kq9e::net::set_direct(app.settings.direct);
        if (app.settings.ra_enabled && app.rt) {
            // Hold is set at launch because mod changes require a restart (mods_restart_needed), so
            // ra::set_hold is not applied live; the active set is captured here instead.
            kq9e::ra::init(KQ9E_VERSION_STRING, kq9e::path_to_utf8(data_dir),
                           kq9e::path_to_utf8(rom_path), app.rt, mod_set.active());
        }
        const uint64_t watchdog_start_ms = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        app.last_frame_ms.store(watchdog_start_ms, std::memory_order_relaxed);
        app.last_ui_ms.store(watchdog_start_ms, std::memory_order_relaxed);
        std::atomic<bool> watchdog_stop{false};
        std::thread watchdog;
        try {
        watchdog = std::thread([&app, &watchdog_stop, watchdog_start_ms] {
            uint64_t observed_frames = app.emulated_frames.load(std::memory_order_relaxed);
            uint64_t interval_frames = observed_frames;
            uint64_t interval_start = watchdog_start_ms;
            kq9e::StallTracker tracker;
            bool was_active = false;
            uint64_t stall_since = 0;
            while (!watchdog_stop.load(std::memory_order_relaxed)) {
                std::this_thread::sleep_for(std::chrono::seconds(1));
                const uint64_t now = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
                const uint64_t frames = app.emulated_frames.load(std::memory_order_relaxed);
                const uint64_t last_frame = app.last_frame_ms.load(std::memory_order_relaxed);
                const uint64_t last_ui = app.last_ui_ms.load(std::memory_order_relaxed);
                const bool active = app.in_gameplay.load(std::memory_order_relaxed) &&
                                    !app.window_minimized.load(std::memory_order_relaxed);
                if (!active) {
                    tracker.disarm();
                    was_active = false;
                    interval_start = now;
                    interval_frames = frames;
                    observed_frames = interval_frames;
                    continue;
                }
                if (!was_active) {
                    tracker.arm(now);
                    app.last_frame_ms.store(now, std::memory_order_relaxed);
                    was_active = true;
                    observed_frames = frames;
                    interval_start = now;
                    interval_frames = frames;
                }
                if (frames != observed_frames) {
                    tracker.frame(now);
                    observed_frames = frames;
                }
                const auto event = tracker.poll(now);
                const uint64_t frame_age = now >= last_frame ? (now - last_frame) / 1000 : 0;
                const uint64_t ui_age = now >= last_ui ? (now - last_ui) / 1000 : 0;
                if (event == kq9e::StallTracker::Event::Stall) {
                    stall_since = now;
                    app.log("stall: no emulated frame for " + std::to_string(frame_age) +
                            "s (ui last ran " + std::to_string(ui_age) + "s ago)");
                } else if (event == kq9e::StallTracker::Event::Resumed) {
                    app.log("stall: resumed after " + std::to_string(
                        now >= stall_since ? (now - stall_since) / 1000 : 0) + "s");
                }
                if (now >= interval_start && now - interval_start >= 60000) {
                    app.log("frames: " + std::to_string(frames - interval_frames) + " in last 60s");
                    interval_frames = frames;
                    interval_start = now;
                }
            }
        });
        } catch (...) {
            app.log("stall watchdog unavailable");
        }
        struct WatchdogGuard {
            std::atomic<bool>& stop;
            std::thread& worker;
            void shutdown() {
                stop.store(true, std::memory_order_relaxed);
                if (worker.joinable()) worker.join();
            }
            ~WatchdogGuard() { shutdown(); }
        } watchdog_guard{watchdog_stop, watchdog};
        rc = rt->run();
        watchdog_guard.shutdown();
        kq9e::ra::shutdown();
        app.save_window_size(true);
        app.rt = nullptr;
    }
    const bool restart = app.restart;
    app.shutdown();
    if (restart) {
#ifdef _WIN32
        relaunch(argc, argv);
#else
        std::vector<char*> exec_args(argv, argv + argc);
        exec_args.push_back(nullptr);
        execv("/proc/self/exe", exec_args.data());
#endif
    }
    return rc;
}
