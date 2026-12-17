#include "rom_server.hpp"

#ifndef _WIN32
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <csignal>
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

namespace kq9e {
namespace {
// Adapted from PokeMMO-Prospero loader upload_server.c and platform_ps5.c (GPL-3.0-or-later).
std::mutex state_mutex;
int listen_fd = -1;
int bound_port = 0;
bool running = false;
std::thread worker;
std::string root_dir;
std::string cached_url;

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
void server_log(const std::string& message) noexcept {
#if defined(__PROSPERO__)
    constexpr bool always = true;
#else
    constexpr bool always = false;
#endif
    const char* enabled = std::getenv("KQ9E_ROM_SERVER_LOG");
    if (!always && (!enabled || std::strcmp(enabled, "1") != 0)) return;
    try {
        const auto dir = std::filesystem::path(root_dir) / "logs";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) return;
        std::ofstream out(dir / "rom-server.log", std::ios::app);
        if (out) out << message << '\n';
    } catch (...) {
    }
}
std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
bool valid_name(std::string name) {
    const auto slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name.erase(0, slash + 1);
    if (name.empty() || name.size() > 128 || name[0] == '.' || name.find("..") != std::string::npos) return false;
    for (unsigned char c : name) if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-')) return false;
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    const std::string ext = lower(name.substr(dot));
    return ext == ".nds" || ext == ".srl" || ext == ".dsi" || ext == ".cia";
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
std::filesystem::path newest_log() {
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates;
    for (const auto& dir : {fs::path(root_dir) / "logs", fs::path(root_dir)}) {
        std::error_code ec;
        if (!fs::exists(dir, ec)) continue;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            const auto n = it->path().filename().string();
            if (it->is_regular_file(ec) && ((n.rfind("log-", 0) == 0 && it->path().extension() == ".txt") || n == "ntr-fatal.log")) candidates.push_back(it->path());
        }
    }
    fs::path best; std::filesystem::file_time_type time{};
    for (const auto& p : candidates) { std::error_code ec; auto t = fs::last_write_time(p, ec); if (!ec && (best.empty() || t > time)) { best = p; time = t; } }
    return best;
}
void handle(int fd) {
    timeval timeout{30, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    std::string raw;
    if (!read_headers(fd, raw)) { response(fd, 400, "Bad Request", "text/plain", "bad request\n"); return; }
    auto end = raw.find("\r\n\r\n");
    if (end == std::string::npos || raw.size() < end + 4) {
        response(fd, 400, "Bad Request", "text/plain", "bad request\n");
        return;
    }
    std::istringstream lines(raw.substr(0, end));
    std::string method, path, version; lines >> method >> path >> version;
    if (method.empty() || path.empty()) { response(fd, 400, "Bad Request", "text/plain", "bad request\n"); return; }
    size_t length = 0; bool has_length = false;
    std::string line; std::getline(lines, line);
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto colon = line.find(':'); if (colon == std::string::npos) continue;
        if (lower(line.substr(0, colon)) == "content-length") {
            try {
                const auto parsed = std::stoull(line.substr(colon + 1));
                if (parsed > 256u * 1024u * 1024u) {
                    response(fd, 413, "Payload Too Large", "text/plain", "upload too large\n");
                    return;
                }
                length = static_cast<size_t>(parsed);
                has_length = true;
            } catch (...) { response(fd,400,"Bad Request","text/plain","bad length\n"); return; }
        }
    }
    if (method != "GET" && method != "PUT") { response(fd,405,"Method Not Allowed","text/plain","method not allowed\n"); return; }
    if (method == "GET" && path == "/") { const auto body = page(); response(fd,200,"OK","text/html; charset=utf-8",body); server_log("GET / -> 200"); return; }
    if (method == "GET" && path == "/log") {
        auto p = newest_log(); if (p.empty()) { response(fd,404,"Not Found","text/plain","no log yet\n"); server_log("GET /log -> 404"); return; }
        std::ifstream in(p, std::ios::binary); std::string body((std::istreambuf_iterator<char>(in)), {});
        if (!in && body.empty()) { response(fd, 404, "Not Found", "text/plain", "no log yet\n"); return; }
        // Return the selected log as an attachment.
        const std::string h = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: " + std::to_string(body.size()) + "\r\nContent-Disposition: attachment; filename=\"log.txt\"\r\nConnection: close\r\n\r\n";
        send_all(fd,h.data(),h.size()); send_all(fd,body.data(),body.size()); server_log("GET /log -> 200"); return;
    }
    if (method != "PUT" || path.rfind("/upload/",0) != 0) { response(fd,404,"Not Found","text/plain","not found\n"); return; }
    std::string name = path.substr(8); auto q = name.find('?'); if (q != std::string::npos) name.resize(q);
    const auto slash = name.find_last_of("/\\"); if (slash != std::string::npos) name.erase(0, slash + 1);
    if (!valid_name(name)) { response(fd,400,"Bad Request","text/plain","bad filename\n"); return; }
    constexpr size_t max_size = 256u * 1024u * 1024u;
    if (!has_length || length > max_size) { response(fd,length > max_size ? 413 : 400,length > max_size ? "Payload Too Large" : "Bad Request","text/plain","invalid content length\n"); return; }
    namespace fs = std::filesystem; std::error_code ec; fs::create_directories(fs::path(root_dir)/"uploads",ec);
    const fs::path final = fs::path(root_dir)/"uploads"/name, part = final.string()+".part";
    int out = open(part.c_str(), O_CREAT|O_TRUNC|O_WRONLY, 0644);
    if (out < 0) { response(fd,500,"Internal Server Error","text/plain","write failed\n"); return; }
    size_t have = raw.size() - (end + 4); const char* body = raw.data() + end + 4;
    bool ok = true;
    auto write_chunk = [&](const char* p,size_t n) { while(n) { ssize_t w=write(out,p,n); if(w<=0){ok=false;return;} p+=w;n-=static_cast<size_t>(w); } };
    if (have > length) have = length;
    write_chunk(body,have);
    std::vector<char> buf(65536);
    size_t remaining=length-have;
    while(ok && remaining) { ssize_t n=recv(fd,buf.data(),std::min(remaining,buf.size()),0); if(n<=0){ok=false;break;} write_chunk(buf.data(),static_cast<size_t>(n)); remaining-=static_cast<size_t>(n); }
    if (ok && fsync(out) != 0) ok=false;
    if (close(out) != 0) ok=false;
    if (!ok || rename(part.c_str(),final.c_str()) != 0) { unlink(part.c_str()); response(fd,500,"Internal Server Error","text/plain","write failed\n"); return; }
    response(fd,200,"OK","text/plain","ok\n");
    server_log("PUT " + name + " bytes=" + std::to_string(length));
}
void loop() {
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
            try {
                handle(client);
            } catch (...) {
                try {
                    response(client, 500, "Internal Server Error", "text/plain", "internal server error\n");
                } catch (...) {
                }
            }
            close(client);
        }
    } catch (...) {
    }
}
}
bool rom_server_start(const std::string& base_dir, int port) {
#ifndef __PROSPERO__
    const char* enabled = std::getenv("KQ9E_ROM_SERVER"); if (!enabled || std::strcmp(enabled,"1") != 0) return false;
#endif
    std::lock_guard lock(state_mutex); if (running) return true;
    std::signal(SIGPIPE, SIG_IGN);
    root_dir=base_dir;
    for(int candidate=port;candidate<=port+3;++candidate){
        int fd=socket(AF_INET,SOCK_STREAM,0); if(fd<0) continue;
        int yes=1; setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes)); sockaddr_in addr{}; addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_ANY);addr.sin_port=htons(static_cast<uint16_t>(candidate));
        if(bind(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0&&listen(fd,4)==0){listen_fd=fd;bound_port=candidate;break;} close(fd);
    }
    if(listen_fd<0)return false;
    cached_url = "http://" + local_ip() + ":" + std::to_string(bound_port);
    running=true;
    try {
        worker=std::thread(loop);
    } catch (...) {
        close(listen_fd); listen_fd=-1; bound_port=0; cached_url.clear(); running=false;
        return false;
    }
    server_log("listen port " + std::to_string(bound_port));
    return true;
}
void rom_server_stop() {
    { std::lock_guard lock(state_mutex); if(!running)return; running=false; }
    if(worker.joinable())worker.join();
    std::lock_guard lock(state_mutex); if(listen_fd>=0)close(listen_fd);listen_fd=-1;bound_port=0;cached_url.clear();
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
