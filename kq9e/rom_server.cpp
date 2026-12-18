#include "rom_server.hpp"

#ifndef _WIN32
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>

#ifdef __PROSPERO__
extern "C" const char *ps5_shim_basepath_report(void);
#endif

namespace kq9e {
namespace {
// Adapted from PokeMMO-Prospero loader upload_server.c and platform_ps5.c (GPL-3.0-or-later).
std::mutex state_mutex;
std::mutex lifecycle_mutex;
std::mutex log_mutex;
std::condition_variable handlers_done;
size_t active_handlers = 0;
int listen_fd = -1;
int bound_port = 0;
bool running = false;
std::thread worker;
std::string root_dir;
std::string cached_url;
std::string last_upload_error;
std::string uploads_mkdir_result = "not attempted";
std::mutex manifest_mutex;

bool send_all(int fd, const char* data, size_t size) {
    while (size) {
        int flags = 0;
#ifdef MSG_NOSIGNAL
        flags |= MSG_NOSIGNAL;
#endif
        const ssize_t n = send(fd, data, size, flags);
        if (n <= 0) return false;
        data += n; size -= static_cast<size_t>(n);
    }
    return true;
}
void response(int fd, int status, const char* reason, const char* type, std::string_view body,
              const char* extra = "") {
    const std::string header = "HTTP/1.1 " + std::to_string(status) + " " + reason +
        "\r\nContent-Type: " + type + "\r\nContent-Length: " + std::to_string(body.size()) +
        "\r\nConnection: close\r\n" + extra + "\r\n";
    send_all(fd, header.data(), header.size());
    send_all(fd, body.data(), body.size());
}
bool read_headers(int fd, std::string& buffer) {
    char chunk[1024];
    while (buffer.find("\r\n\r\n") == std::string::npos && buffer.size() <= 16384) {
        const ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) return false;
        buffer.append(chunk, static_cast<size_t>(n));
    }
    return buffer.find("\r\n\r\n") != std::string::npos;
}
void server_log(const std::string& root, const std::string& message) noexcept {
#if defined(__PROSPERO__)
    constexpr bool always = true;
#else
    constexpr bool always = false;
#endif
    const char* enabled = std::getenv("KQ9E_ROM_SERVER");
    if (!always && (!enabled || std::strcmp(enabled, "1") != 0)) return;
    try {
        const auto dir = std::filesystem::path(root) / "logs";
        if (mkdir(dir.c_str(), 0755) != 0 && errno != EEXIST) return;
        std::lock_guard lock(log_mutex);
        const auto path = dir / "rom-server.log";
        std::error_code ec;
        ec.clear();
        const auto size = std::filesystem::file_size(path, ec);
        const auto mode = !ec && size > 64u * 1024u ? std::ios::trunc : std::ios::app;
        std::ofstream out(path, mode);
        if (out) { out << message << '\n'; out.flush(); }
    } catch (...) {
    }
}
std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
bool valid_name(std::string name) {
    if (name.empty() || name.size() > 200 || name[0] == '.' || name.find("..") != std::string::npos ||
        name.find('/') != std::string::npos || name.find('\\') != std::string::npos)
        return false;
    for (unsigned char c : name)
        if (c < 0x20 || c == 0x7f) return false;
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    const std::string ext = lower(name.substr(dot));
    return ext == ".nds" || ext == ".srl" || ext == ".dsi" || ext == ".cia";
}
int hex_value(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
std::string percent_decode(std::string_view value) {
    std::string decoded;
    decoded.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size()) {
            const int high = hex_value(static_cast<unsigned char>(value[i + 1]));
            const int low = hex_value(static_cast<unsigned char>(value[i + 2]));
            if (high >= 0 && low >= 0) {
                decoded.push_back(static_cast<char>((high << 4) | low));
                i += 2;
                continue;
            }
        }
        decoded.push_back(value[i]);
    }
    return decoded;
}
std::string page() {
    return R"HTML(<!doctype html><meta name="viewport" content="width=device-width"><title>Four Swords Recomp</title><style>body{background:#101810;color:#d8ead8;font:16px sans-serif;max-width:620px;margin:12vh auto;padding:24px}h1{color:#6fda7b}button,input{padding:12px}#status{margin-top:16px;color:#8fda9a}a{color:#8fda9a}</style><h1>Four Swords Recomp</h1><p>Choose your Four Swords Anniversary Edition ROM (USA or Europe, .nds/.srl/.dsi/.cia). It is saved on the PS5. Then press Cross on the console.</p><input id="file" type="file" accept=".nds,.srl,.dsi,.cia"><div id="status"></div><p><a href="/log">Download the log</a></p><script>const i=document.querySelector('#file'),s=document.querySelector('#status');i.onchange=()=>{const f=i.files[0];if(!f)return;const x=new XMLHttpRequest();x.open('PUT','/upload/'+encodeURIComponent(f.name));x.upload.onprogress=e=>{if(e.lengthComputable)s.textContent=`Uploading ${Math.floor(e.loaded/e.total*100)}%`};x.onload=()=>s.textContent=x.status===200?'Upload complete. Press Cross on the console.':'Upload failed ('+x.status+')';x.onerror=()=>s.textContent='Upload failed';s.textContent='Uploading…';x.send(f)};</script>)HTML";
}
std::string local_ip() {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return "127.0.0.1";
    sockaddr_in peer{}; peer.sin_family = AF_INET; peer.sin_port = htons(53);
    inet_pton(AF_INET, "1.1.1.1", &peer.sin_addr);
    std::string ip = "127.0.0.1";
    if (connect(fd, reinterpret_cast<sockaddr*>(&peer), sizeof(peer)) == 0) {
        sockaddr_in local{}; socklen_t len = sizeof(local);
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&local), &len) == 0) ip = inet_ntoa(local.sin_addr);
    }
    close(fd); return ip;
}
std::vector<std::filesystem::path> log_candidates(const std::string& root) {
    const auto pid = std::to_string(getpid());
    return {std::filesystem::path(root) / "logs" / ("log-" + pid + ".log"),
            std::filesystem::path(root) / "logs" / "crash.txt",
            std::filesystem::path(root) / "logs" / "rom-server.log",
            std::filesystem::path(root) / "logs" / "crash.prev",
            std::filesystem::path(root) / "logs" / "ntr-fatal.log",
            std::filesystem::path(root) / ("log-" + pid + ".log")};
}
bool stat_candidate(const std::filesystem::path& path, struct stat& info) {
    return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0;
}
std::filesystem::path newest_log(const std::string& root) {
    for (const auto& path : log_candidates(root)) {
        struct stat info{};
        if (stat_candidate(path, info)) return path;
    }
    return {};
}
bool valid_log_filename(const std::string& name) {
    if (name.empty() || name.find("..") != std::string::npos) return false;
    for (unsigned char c : name)
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
            return false;
    return name.rfind("log-", 0) == 0 || name == "crash.txt" || name == "crash.prev" ||
           name == "exit.txt" || name == "stderr.txt" ||
           name == "rom-server.log" || name == "ntr-fatal.log";
}
bool valid_generated_filename(const std::string& name) {
    if (name == "func_table.c" || name == "funcs.h") return true;
    if (name.size() != 11 || name.compare(0, 6, "funcs_") != 0 ||
        name.compare(9, 2, ".c") != 0)
        return false;
    for (size_t i = 6; i < 9; ++i)
        if (name[i] < '0' || name[i] > '9') return false;
    const int index = (name[6] - '0') * 100 + (name[7] - '0') * 10 + (name[8] - '0');
    return index <= 63;
}
std::string directory_listing(const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(dir, ec)) return dir.string() + ": (missing)\n";
    if (ec) return dir.string() + ": (error: " + ec.message() + ")\n";
    std::string result = dir.string() + ":\n";
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code item_ec;
        const auto status = it->symlink_status(item_ec);
        const char* type = item_ec ? "unknown" : fs::is_directory(status) ? "dir" : fs::is_regular_file(status) ? "file" : "other";
        const auto size = !item_ec && fs::is_regular_file(status) ? it->file_size(item_ec) : 0;
        result += it->path().filename().string() + " " + type + " " +
                  (item_ec ? std::string("?") : std::to_string(size)) + "\n";
    }
    if (ec) result += "(listing error: " + ec.message() + ")\n";
    return result;
}
std::string no_log_diagnostics(const std::string& root) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const bool logs_exists = fs::is_directory(fs::path(root) / "logs", ec);
    ec.clear();
    const bool uploads_exists = fs::is_directory(fs::path(root) / "uploads", ec);
    std::string upload_error;
    std::string mkdir_result;
    { std::lock_guard lock(state_mutex); upload_error = last_upload_error; mkdir_result = uploads_mkdir_result; }
    std::string body = "no log yet\nroot=" + root + "\nlogs_exists=" + (logs_exists ? "yes" : "no") +
           "\nuploads_exists=" + (uploads_exists ? "yes" : "no") +
           "\nupload_error=" + (upload_error.empty() ? "(none)" : upload_error) +
           "\nuploads_mkdir=" + mkdir_result +
           "\nfilesystem_error=" + (ec ? ec.message() : "(none)") + "\n";
    for (const auto& candidate : log_candidates(root)) {
        struct stat info{};
        const bool exists = stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode);
        body += "cand=" + candidate.string() + " exists=" + (exists ? "y" : "n") +
                " size=" + std::to_string(exists ? info.st_size : 0) + "\n";
    }
#ifdef __PROSPERO__
    const char *report = ps5_shim_basepath_report();
    body += "base_probe:\n";
    if (report) body += report;
    body += "\n";
#endif
    return body;
}
bool directory_state(const std::filesystem::path& path, bool& exists, bool& is_dir) {
    std::error_code ec;
    exists = std::filesystem::exists(path, ec);
    const bool exists_ok = !ec;
    ec.clear();
    is_dir = std::filesystem::is_directory(path, ec);
    return exists_ok && !ec;
}
void request_log(const std::string& root, const std::string& method, const std::string& path,
                 int status, size_t bytes) {
    server_log(root, method + " " + path + " -> " + std::to_string(status) +
                     " bytes=" + std::to_string(bytes));
}
void write_upload_manifest(const std::string& root, const std::filesystem::path& file, size_t size) noexcept {
    try {
        std::lock_guard lock(manifest_mutex);
        std::error_code ec;
        const auto absolute = std::filesystem::absolute(file, ec);
        const std::string file_path = (ec ? file : absolute).string();
        const auto manifest = std::filesystem::path(root) / "latest.txt";
        const auto part = std::filesystem::path(root) / "latest.txt.part";
        {
            errno = 0;
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            if (!out) {
                server_log(root, "manifest write failed: " + std::string(std::strerror(errno ? errno : EIO)));
                return;
            }
            out << file_path << '\n' << size << '\n';
            out.flush();
            if (!out) {
                out.close();
                unlink(part.c_str());
                server_log(root, "manifest write failed: stream error");
                return;
            }
        }
        if (rename(part.c_str(), manifest.c_str()) != 0) {
            const std::string error = std::strerror(errno);
            unlink(part.c_str());
            server_log(root, "manifest rename failed: " + error);
        }
    } catch (...) {
        server_log(root, "manifest write failed: exception");
    }
}
void handle(int fd, const std::string& root) {
    timeval timeout{10, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    std::string raw;
    if (!read_headers(fd, raw)) { response(fd, 400, "Bad Request", "text/plain", "bad request\n"); request_log(root, "-", "-", 400, 0); return; }
    auto end = raw.find("\r\n\r\n");
    if (end == std::string::npos || raw.size() < end + 4) {
        response(fd, 400, "Bad Request", "text/plain", "bad request\n");
        request_log(root, "-", "-", 400, 0);
        return;
    }
    std::istringstream lines(raw.substr(0, end));
    std::string method, path, version; lines >> method >> path >> version;
    if (method.empty() || path.empty()) { response(fd, 400, "Bad Request", "text/plain", "bad request\n"); request_log(root, method, path, 400, 0); return; }
    size_t length = 0; bool has_length = false, expect_continue = false;
    std::string line; std::getline(lines, line);
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto colon = line.find(':'); if (colon == std::string::npos) continue;
        const auto key = lower(line.substr(0, colon));
        if (key == "expect" && lower(line.substr(colon + 1)).find("100-continue") != std::string::npos)
            expect_continue = true;
        if (key == "content-length") {
            try {
                const auto parsed = std::stoull(line.substr(colon + 1));
                if (parsed > 256u * 1024u * 1024u) {
                    response(fd, 413, "Payload Too Large", "text/plain", "upload too large\n");
                    request_log(root, method, path, 413, 17);
                    return;
                }
                length = static_cast<size_t>(parsed);
                has_length = true;
            } catch (...) { response(fd,400,"Bad Request","text/plain","bad length\n"); request_log(root, method, path, 400, 11); return; }
        }
    }
    if (expect_continue && method == "PUT") send_all(fd, "HTTP/1.1 100 Continue\r\n\r\n", 25);
    if (method != "GET" && method != "PUT") { response(fd,405,"Method Not Allowed","text/plain","method not allowed\n"); request_log(root, method, path, 405, 18); return; }
    if (method == "GET" && path == "/log") {
        auto p = newest_log(root); if (p.empty()) { const auto body = no_log_diagnostics(root); response(fd,404,"Not Found","text/plain",body); request_log(root, method, path, 404, body.size()); return; }
        std::ifstream in(p, std::ios::binary); std::string body((std::istreambuf_iterator<char>(in)), {});
        if (!in && body.empty()) { const auto diagnostic = no_log_diagnostics(root); response(fd, 404, "Not Found", "text/plain", diagnostic); return; }
        // Return the selected log as an attachment.
        const std::string h = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: " + std::to_string(body.size()) + "\r\nContent-Disposition: attachment; filename=\"log.txt\"\r\nConnection: close\r\n\r\n";
        send_all(fd,h.data(),h.size()); send_all(fd,body.data(),body.size()); request_log(root, method, path, 200, body.size()); return;
    }
    const auto query_at = path.find('?');
    const std::string route_path = path.substr(0, query_at);
    if (method == "GET" && route_path.rfind("/gen/", 0) == 0) {
        const std::string name = route_path.substr(5);
        if (!valid_generated_filename(name)) {
            response(fd, 404, "Not Found", "text/plain", "generated file not found\n");
            request_log(root, method, path, 404, 25);
            return;
        }
        const auto file = std::filesystem::path(root) / "game" / "work" / "gen" / name;
        struct stat info{};
        if (stat(file.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
            response(fd, 404, "Not Found", "text/plain", "generated file not found\n");
            request_log(root, method, path, 404, 25);
            return;
        }
        std::ifstream in(file, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), {});
        const std::string header = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nContent-Disposition: attachment; filename=\"" + name +
            "\"\r\nConnection: close\r\n\r\n";
        send_all(fd, header.data(), header.size());
        send_all(fd, body.data(), body.size());
        request_log(root, method, path, 200, body.size());
        return;
    }
    if (method == "GET" && route_path == "/gensizes") {
        const auto gen = std::filesystem::path(root) / "game" / "work" / "gen";
        std::string body;
        const auto append_size = [&](const std::string& name) {
            struct stat info{};
            const auto file = gen / name;
            body += name + " ";
            if (stat(file.c_str(), &info) == 0 && S_ISREG(info.st_mode))
                body += std::to_string(static_cast<unsigned long long>(info.st_size));
            else
                body += "MISSING";
            body += "\n";
        };
        append_size("func_table.c");
        append_size("funcs.h");
        for (int i = 0; i < 64; ++i) {
            char name[32];
            std::snprintf(name, sizeof name, "funcs_%03d.c", i);
            append_size(name);
        }
        response(fd, 200, "OK", "text/plain", body);
        request_log(root, method, path, 200, body.size());
        return;
    }
    if (method == "GET" && (path.rfind("/logfile/", 0) == 0 || path.rfind("/logfile?", 0) == 0)) {
        std::string name;
        if (path.rfind("/logfile/", 0) == 0) {
            name = path.substr(9);
            const auto query = name.find('?');
            if (query != std::string::npos) name.resize(query);
        } else {
            const std::string query = path.substr(9);
            size_t offset = 0;
            while (offset <= query.size()) {
                const auto end = query.find('&', offset);
                const std::string item = query.substr(offset, end == std::string::npos ? end : end - offset);
                if (item.rfind("name=", 0) == 0) {
                    if (!name.empty()) { name.clear(); break; }
                    name = item.substr(5);
                }
                if (end == std::string::npos) break;
                offset = end + 1;
            }
        }
        if (!valid_log_filename(name)) {
            response(fd, 404, "Not Found", "text/plain", "log file not found\n");
            request_log(root, method, path, 404, 19);
            return;
        }
        auto file = std::filesystem::path(root) / "logs" / name;
        struct stat info{};
        if (stat(file.c_str(), &info) != 0 || !S_ISREG(info.st_mode))
            file = std::filesystem::path(root) / name;
        if (stat(file.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
            response(fd, 404, "Not Found", "text/plain", "log file not found\n");
            request_log(root, method, path, 404, 19);
            return;
        }
        std::ifstream in(file, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), {});
        const std::string header = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nContent-Disposition: attachment; filename=\"" + name +
            "\"\r\nConnection: close\r\n\r\n";
        send_all(fd, header.data(), header.size());
        send_all(fd, body.data(), body.size());
        request_log(root, method, path, 200, body.size());
        return;
    }
    if (method == "GET" && (path == "/crash" || path == "/crash-prev")) {
        const bool previous = path == "/crash-prev";
        const auto crash_path = std::filesystem::path(root) / "logs" / (previous ? "crash.prev" : "crash.txt");
        struct stat crash_info{};
        if (stat(crash_path.c_str(), &crash_info) != 0 || !S_ISREG(crash_info.st_mode)) {
            response(fd, 404, "Not Found", "text/plain", "no crash report\n");
            request_log(root, method, path, 404, 16);
            return;
        }
        std::ifstream in(crash_path, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), {});
        const std::string header = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: " +
            std::to_string(body.size()) +
            "\r\nContent-Disposition: attachment; filename=\"" +
            std::string(previous ? "crash.prev" : "crash.txt") +
            "\"\r\nConnection: close\r\n\r\n";
        send_all(fd, header.data(), header.size());
        send_all(fd, body.data(), body.size());
        request_log(root, method, path, 200, body.size());
        return;
    }
    if (method == "GET" && path == "/debug") {
        bool is_running;
        { std::lock_guard lock(state_mutex); is_running = running; }
        std::string body = "root=" + root + "\npid=" + std::to_string(getpid()) +
                           "\nrunning=" + (is_running ? "yes" : "no") + "\nrom_server 2\n";
        bool root_exists = false, root_dir_exists = false;
        bool logs_exists = false, logs_dir_exists = false;
        bool uploads_exists = false, uploads_dir_exists = false;
        directory_state(root, root_exists, root_dir_exists);
        directory_state(std::filesystem::path(root) / "logs", logs_exists, logs_dir_exists);
        directory_state(std::filesystem::path(root) / "uploads", uploads_exists, uploads_dir_exists);
        body += "root_exists=" + std::string(root_exists ? "yes" : "no") +
                " root_is_directory=" + (root_dir_exists ? "yes" : "no") + "\n";
        body += "logs_exists=" + std::string(logs_exists ? "yes" : "no") +
                " logs_is_directory=" + (logs_dir_exists ? "yes" : "no") + "\n";
        body += "uploads_exists=" + std::string(uploads_exists ? "yes" : "no") +
                " uploads_is_directory=" + (uploads_dir_exists ? "yes" : "no") + "\n";
        std::string manifest_content;
        std::string manifest_path;
        const auto manifest = std::filesystem::path(root) / "latest.txt";
        std::ifstream manifest_file(manifest, std::ios::binary);
        if (manifest_file && std::getline(manifest_file, manifest_content)) {
            if (!manifest_content.empty() && manifest_content.back() == '\r') manifest_content.pop_back();
            manifest_path = manifest.string();
        }
        struct stat manifest_stat{};
        const bool manifest_exists = stat(manifest.c_str(), &manifest_stat) == 0 && S_ISREG(manifest_stat.st_mode);
        body += "manifest=" + (manifest_path.empty() ? std::string("(none)") : manifest_path) +
                " exists=" + (manifest_exists ? "yes" : "no") +
                " content=" + (manifest_content.empty() ? "(none)" : manifest_content) + "\n";
        std::string mkdir_result;
        { std::lock_guard lock(state_mutex); mkdir_result = uploads_mkdir_result; }
        body += "uploads_mkdir=" + mkdir_result + "\n";
        for (const auto& candidate : log_candidates(root)) {
            struct stat info{};
            const bool exists = stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode);
            body += "cand=" + candidate.string() + " exists=" + (exists ? "y" : "n") +
                    " size=" + std::to_string(exists ? info.st_size : 0) + "\n";
        }
        body += directory_listing(root);
        body += directory_listing(std::filesystem::path(root) / "logs");
        body += directory_listing(std::filesystem::path(root) / "uploads");
#ifdef __PROSPERO__
        const char *report = ps5_shim_basepath_report();
        body += "base_probe:\n";
        if (report) body += report;
        body += "\n";
#endif
        response(fd, 200, "OK", "text/plain", body);
        request_log(root, method, path, 200, body.size());
        return;
    }
    if (method == "GET" && (path.empty() || path == "/" || path == "/index.html" ||
                            path.back() == '/' || path.find('.') == std::string::npos)) {
        const auto body = page();
        response(fd,200,"OK","text/html; charset=utf-8",body);
        request_log(root, method, path, 200, body.size());
        return;
    }
    if (method != "PUT" || path.rfind("/upload/",0) != 0) { response(fd,404,"Not Found","text/plain","not found\n"); request_log(root, method, path, 404, 10); return; }
    std::string name = path.substr(8); auto q = name.find('?'); if (q != std::string::npos) name.resize(q);
    const auto slash = name.find_last_of("/\\"); if (slash != std::string::npos) name.erase(0, slash + 1);
    name = percent_decode(name);
    if (!valid_name(name)) { response(fd,400,"Bad Request","text/plain","bad filename\n"); request_log(root, method, path, 400, 13); return; }
    constexpr size_t max_size = 256u * 1024u * 1024u;
    if (!has_length || length > max_size) { const int status = length > max_size ? 413 : 400; response(fd,status,length > max_size ? "Payload Too Large" : "Bad Request","text/plain","invalid content length\n"); request_log(root, method, path, status, 24); return; }
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(fs::path(root) / "uploads", ec);
    const bool use_uploads_dir = !ec;
    if (ec) {
        const std::string error = ec.message();
        { std::lock_guard lock(state_mutex); last_upload_error = error; }
        server_log(root, "uploads directory unavailable; storing at root: " + error);
    }
    const fs::path final = (use_uploads_dir ? fs::path(root) / "uploads" : fs::path(root)) / name;
    const fs::path part = final.string() + ".part";
    int out = open(part.c_str(), O_CREAT|O_TRUNC|O_WRONLY, 0644);
    if (out < 0) {
        const std::string error = std::strerror(errno);
        { std::lock_guard lock(state_mutex); last_upload_error = error; }
        server_log(root, "PUT " + name + " open failed: " + error);
        response(fd,500,"Internal Server Error","text/plain","write failed: " + error + "\n");
        request_log(root, method, path, 500, 0);
        return;
    }
    if (use_uploads_dir) { std::lock_guard lock(state_mutex); last_upload_error.clear(); }
    server_log(root, "upload start " + name + " bytes=" + std::to_string(length));
    timeval body_timeout{60, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &body_timeout, sizeof(body_timeout));
    size_t have = raw.size() - (end + 4); const char* body = raw.data() + end + 4;
    bool ok = true;
    int write_errno = 0;
    auto write_chunk = [&](const char* p,size_t n) { while(n) { ssize_t w=write(out,p,n); if(w<0 && errno==EINTR) continue; if(w<=0){write_errno=errno;ok=false;return;} p+=w;n-=static_cast<size_t>(w); } };
    if (have > length) have = length;
    write_chunk(body,have);
    std::vector<char> buf(65536);
    size_t remaining=length-have;
    while(ok && remaining) { ssize_t n=recv(fd,buf.data(),std::min(remaining,buf.size()),0); if(n<=0){ok=false;break;} write_chunk(buf.data(),static_cast<size_t>(n)); remaining-=static_cast<size_t>(n); }
    if (ok && fsync(out) != 0) { write_errno=errno; ok=false; }
    if (close(out) != 0) { if (ok) write_errno=errno; ok=false; }
    if (!ok) {
        const std::string error = std::strerror(write_errno ? write_errno : EIO);
        { std::lock_guard lock(state_mutex); last_upload_error = error; }
        unlink(part.c_str());
        server_log(root, "PUT " + name + " write failed: " + error);
        response(fd,500,"Internal Server Error","text/plain","write failed: " + error + "\n");
        request_log(root, method, path, 500, length - remaining);
        return;
    }
    if (rename(part.c_str(),final.c_str()) != 0) {
        const std::string error = std::strerror(errno);
        { std::lock_guard lock(state_mutex); last_upload_error = error; }
        unlink(part.c_str());
        server_log(root, "PUT " + name + " rename failed: " + error);
        response(fd,500,"Internal Server Error","text/plain","write failed: " + error + "\n");
        request_log(root, method, path, 500, length);
        return;
    }
    response(fd,200,"OK","text/plain","ok\n");
    write_upload_manifest(root, final, length);
    server_log(root, "upload finish " + name + " bytes=" + std::to_string(length));
    request_log(root, method, path, 200, length);
}
void loop(std::string root) {
    try {
        while (true) {
            int fd;
            { std::lock_guard lock(state_mutex); if (!running) break; fd=listen_fd; }
            if (fd < 0) break;
            pollfd pfd{fd,POLLIN,0};
            int ready = poll(&pfd,1,250);
            if (ready < 0) {
                if (errno == EINTR) continue;
                std::lock_guard lock(state_mutex);
                if (!running || errno == EBADF || errno == EINVAL) break;
                continue;
            }
            if (ready == 0) continue;
            int client = accept(fd,nullptr,nullptr);
            if (client < 0) {
                if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK || errno == EMFILE || errno == ENFILE) continue;
                std::lock_guard lock(state_mutex);
                if (!running || errno == EBADF || errno == EINVAL) break;
                continue;
            }
            {
                std::lock_guard lock(state_mutex);
                if (!running) { close(client); break; }
                ++active_handlers;
            }
            try {
                std::thread connection([client, root] {
                    try {
                        handle(client, root);
                    } catch (...) {
                        try { response(client, 500, "Internal Server Error", "text/plain", "internal server error\n"); } catch (...) {}
                    }
                    close(client);
                    { std::lock_guard lock(state_mutex); --active_handlers; }
                    handlers_done.notify_all();
                });
                try {
                    connection.detach();
                } catch (...) {
                    shutdown(client, SHUT_RDWR);
                    if (connection.joinable()) connection.join();
                }
            } catch (...) {
                close(client);
                { std::lock_guard lock(state_mutex); --active_handlers; }
                handlers_done.notify_all();
            }
        }
    } catch (...) {
    }
}
}
bool rom_server_start(const std::string& base_dir, int port) {
#ifndef __PROSPERO__
    const char* enabled = std::getenv("KQ9E_ROM_SERVER"); if (!enabled || std::strcmp(enabled,"1") != 0) return false;
#endif
    std::lock_guard<std::mutex> lifecycle(lifecycle_mutex);
    std::lock_guard lock(state_mutex); if (running) return true;
    std::signal(SIGPIPE, SIG_IGN);
    root_dir=base_dir;
    const auto uploads_dir = (std::filesystem::path(root_dir) / "uploads").string();
    if (mkdir(uploads_dir.c_str(), 0755) == 0) {
        uploads_mkdir_result = "ok";
    } else {
        const int error = errno;
        struct stat info{};
        uploads_mkdir_result = error == EEXIST && stat(uploads_dir.c_str(), &info) == 0 && S_ISDIR(info.st_mode)
                                   ? "ok"
                                   : std::string("error: ") + std::strerror(error);
    }
    for(int candidate=port;candidate<=port+3;++candidate){
        int fd=socket(AF_INET,SOCK_STREAM,0); if(fd<0) continue;
        int yes=1; setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes)); sockaddr_in addr{}; addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_ANY);addr.sin_port=htons(static_cast<uint16_t>(candidate));
        if(bind(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0&&listen(fd,16)==0){listen_fd=fd;bound_port=candidate;break;} close(fd);
    }
    if(listen_fd<0)return false;
    cached_url = "http://" + local_ip() + ":" + std::to_string(bound_port);
    running=true;
    try {
        worker=std::thread(loop, root_dir);
    } catch (...) {
        close(listen_fd); listen_fd=-1; bound_port=0; cached_url.clear(); running=false;
        return false;
    }
    server_log(root_dir, "listen root=" + root_dir + " port=" + std::to_string(bound_port) + " ip=" + local_ip());
    return true;
}
void rom_server_stop() {
    std::lock_guard<std::mutex> lifecycle(lifecycle_mutex);
    int fd = -1;
    { std::lock_guard lock(state_mutex); if(!running && !worker.joinable()) return; running=false; fd=listen_fd; listen_fd=-1; }
    if (fd >= 0) { shutdown(fd, SHUT_RDWR); close(fd); }
    if(worker.joinable())worker.join();
    {
        std::unique_lock lock(state_mutex);
        handlers_done.wait_for(lock, std::chrono::seconds(1), [] { return active_handlers == 0; });
        bound_port=0;cached_url.clear();
    }
}
std::string rom_server_url() { std::lock_guard lock(state_mutex); return running ? cached_url : std::string{}; }
}
#else
namespace kq9e {
bool rom_server_start(const std::string&, int) { return false; }
void rom_server_stop() {}
std::string rom_server_url() { return {}; }
}
#endif
