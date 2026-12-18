#include "ra.hpp"

#include "http_client.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// SDK headers are C; include in the .cpp only (per task).
extern "C" {
#include "rl_achievements.h"
#include "rl_retroachievements.h"
}

namespace kq9e {
namespace ra {

namespace {

std::function<void(const std::string&)> g_log;
std::mutex g_log_mutex;
ntr::Runtime* g_rt = nullptr;
std::atomic<bool> g_enabled{false};
bool g_initialised = false;

std::mutex g_notice_mutex;
std::vector<Notice> g_notices;

std::mutex g_list_mutex;
std::vector<Achievement> g_list;

// Read callback handed to rl_ach_init.
extern "C" uint32_t ra_read_cb(uint32_t address, uint8_t* buffer, uint32_t num_bytes, void* ud) {
    auto* rt = static_cast<ntr::Runtime*>(ud);
    if (!rt || !buffer || num_bytes == 0) return 0;
    uint32_t real = 0, available = 0;
    if (!map_logical_address(address, real, available)) return 0;
    uint32_t n = num_bytes;
    if (n > available) n = available;
    if (n == 0) return 0;
    return rt->read_memory(real, buffer, n);
}

extern "C" void ra_notice_cb(const rl_ra_notice_t* notice, void* ud) {
    (void)ud;
    if (!notice) return;
    Notice n;
    n.kind = notice->kind;
    n.id = notice->id;
    n.title = notice->title ? notice->title : "";
    n.text = notice->text ? notice->text : "";
    n.image_url = notice->image_url ? notice->image_url : "";
    n.points = notice->points;
    std::lock_guard<std::mutex> lk(g_notice_mutex);
    g_notices.push_back(std::move(n));
}

extern "C" void ra_log_cb(const char* line, void* ud) {
    (void)ud;
    if (!line) return;
    std::string msg = "[RA] ";
    msg += line;
    std::lock_guard<std::mutex> lk(g_log_mutex);
    if (g_log) g_log(msg);
}

extern "C" void ra_list_cb(const rl_ra_achievement_t* a, void* ud) {
    (void)ud;
    if (!a) return;
    Achievement ach;
    ach.group = a->group ? a->group : "";
    ach.id = a->id;
    ach.title = a->title ? a->title : "";
    ach.description = a->description ? a->description : "";
    ach.points = a->points;
    ach.unlocked = a->unlocked != 0;
    ach.progress = a->progress ? a->progress : "";
    ach.image_url = a->image_url ? a->image_url : "";
    std::lock_guard<std::mutex> lk(g_list_mutex);
    g_list.push_back(std::move(ach));
}

}  // namespace

std::atomic<int> g_http_inflight{0};

void set_logger(std::function<void(const std::string&)> log) {
    std::lock_guard<std::mutex> lk(g_log_mutex);
    g_log = std::move(log);
}

bool init(const std::string& version, const std::string& data_dir, const std::string& rom_path,
          ntr::Runtime* rt, bool hold) {
    if (g_initialised) shutdown();
    if (!rt) {
        std::lock_guard<std::mutex> lk(g_log_mutex);
        if (g_log) g_log("[RA] init failed: null runtime");
        return false;
    }
    g_rt = rt;

    // rl_ach_init first.
    int connected = rl_ach_init("nds", ra_read_cb, rt);
    (void)connected;

    rl_ra_set_data_dir(data_dir.c_str());
    rl_ra_on_notice(ra_notice_cb, nullptr);
    rl_ra_on_log(ra_log_cb, nullptr);

    int ok = rl_ra_enable("FourSwordsRecomp", version.c_str());
    if (!ok) {
        std::lock_guard<std::mutex> lk(g_log_mutex);
        if (g_log) g_log("[RA] rl_ra_enable returned 0");
        rl_ach_shutdown();
        g_enabled = false;
        g_initialised = false;
        g_rt = nullptr;
        return false;
    }

    rl_ra_load_game_file(rom_path.c_str());
    rl_ra_hold(hold ? 1 : 0);

    g_enabled = true;
    g_initialised = true;

    {
        std::lock_guard<std::mutex> lk(g_log_mutex);
        if (g_log) {
            std::string msg = "[RA] enabled; user-agent: ";
            msg += rl_ra_user_agent();
            msg += "; status: ";
            msg += std::to_string(rl_ra_status());
            g_log(msg);
        }
    }
    return true;
}

void shutdown() {
    if (!g_initialised) return;
    rl_ach_shutdown();
    g_enabled = false;
    g_initialised = false;
    g_rt = nullptr;
    // Wait briefly for in-flight HTTP workers to finish (detached threads after that are
    // acceptable: the SDK ignores stale callbacks by generation).
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    while (g_http_inflight.load(std::memory_order_relaxed) > 0 &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    {
        std::lock_guard<std::mutex> lk(g_notice_mutex);
        g_notices.clear();
    }
    {
        std::lock_guard<std::mutex> lk(g_list_mutex);
        g_list.clear();
    }
}

bool enabled() { return g_enabled.load(); }
int status() { return rl_ra_status(); }

void login(const std::string& user, const std::string& password) {
    if (!g_initialised) return;
    if (rl_ra_status() == RL_RA_SIGNING_IN) return;
    rl_ra_login(user.c_str(), password.c_str());
}

void logout() { rl_ra_logout(); }

std::string user() {
    const char* u = rl_ra_user();
    return u ? std::string(u) : std::string();
}

std::string game_title() {
    const char* t = rl_ra_game_title();
    return t ? std::string(t) : std::string();
}

std::string user_agent() {
    const char* ua = rl_ra_user_agent();
    return ua ? std::string(ua) : std::string();
}

const char* credit() { return RL_RA_CREDIT; }

void frame() {
    if (!g_initialised) return;
    rl_ach_frame();
}

void idle() {
    if (!g_initialised) return;
    rl_ra_idle();
}

void set_hold(bool hold) {
    rl_ra_hold(hold ? 1 : 0);
}

std::vector<Notice> drain_notices() {
    std::lock_guard<std::mutex> lk(g_notice_mutex);
    std::vector<Notice> out = std::move(g_notices);
    g_notices.clear();
    return out;
}

std::vector<Achievement> list() {
    {
        std::lock_guard<std::mutex> lk(g_list_mutex);
        g_list.clear();
    }
    if (g_initialised) rl_ra_list(ra_list_cb, nullptr);
    std::lock_guard<std::mutex> lk(g_list_mutex);
    return g_list;
}

}  // namespace ra
}  // namespace kq9e

// ---- HTTP adapter (built-in symbols for the SDK, since we do not compile rl_ra_http.c) ----
extern "C" int rl__ra_http_builtin_usable(void) {
#if defined(_WIN32) || defined(__PROSPERO__) || defined(KQ9E_HAVE_CURL)
    return 1;
#else
    return 0;
#endif
}

extern "C" void rl__ra_http_builtin(const char* url, const char* post_data, const char* content_type,
                                    const char* user_agent, rl_ra_http_done_fn done, void* token, void* ud) {
    (void)ud;
    if (!url || !done) {
        if (done) done(token, -1, nullptr, 0);
        return;
    }
    std::string u = url;
    std::string body = post_data ? post_data : "";
    std::string ct = content_type ? content_type : "";
    std::string ua = user_agent ? user_agent : "";
    bool is_post = (post_data != nullptr);

    kq9e::ra::g_http_inflight.fetch_add(1, std::memory_order_relaxed);
    try {
        std::thread worker([u, body, ct, ua, is_post, done, token]() {
            try {
                int status = 0;
                std::string out_body;
                std::string error;
                bool ok = kq9e::http_request(is_post ? "POST" : "GET", u, is_post ? body : std::string(),
                                             is_post ? ct : std::string(), ua, std::string(),
                                             status, out_body, error);
                if (!ok) {
                    done(token, -1, nullptr, 0);
                } else {
                    done(token, status, out_body.empty() ? nullptr : out_body.data(), out_body.size());
                }
            } catch (...) {
                done(token, -1, nullptr, 0);
            }
            kq9e::ra::g_http_inflight.fetch_sub(1, std::memory_order_relaxed);
        });
        worker.detach();
    } catch (...) {
        kq9e::ra::g_http_inflight.fetch_sub(1, std::memory_order_relaxed);
        done(token, -1, nullptr, 0);
    }
}