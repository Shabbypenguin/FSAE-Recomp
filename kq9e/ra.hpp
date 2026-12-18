#pragma once

#include <functional>
#include <string>
#include <vector>

#include "ntr/runtime.hpp"

namespace kq9e {
namespace ra {

// Mirror of RL_RA_NOTICE_* from the SDK (rl_retroachievements.h), kept here so app code
// does not need to include the C SDK header.
enum NoticeKind {
    NoticeSignedIn = 1,
    NoticeSignInFailed = 2,
    NoticeSignInAgain = 3,
    NoticeGameReady = 4,
    NoticeGameNotFound = 5,
    NoticeUnlock = 6,
    NoticeCompleted = 7,
    NoticeProgress = 8,
    NoticeProgressHide = 9,
    NoticeChallengeShow = 10,
    NoticeChallengeHide = 11,
    NoticeServerError = 12,
    NoticeDisconnected = 13,
    NoticeReconnected = 14,
};

// Mirror of RL_RA_* statuses.
enum Status {
    StatusOff = 0,
    StatusSignedOut,
    StatusSigningIn,
    StatusSignedIn,
    StatusLoading,
    StatusActive,
    StatusNoGame,
};

struct Notice {
    int kind = 0;
    uint32_t id = 0;
    std::string title;
    std::string text;
    std::string image_url;
    uint32_t points = 0;
};

struct Achievement {
    std::string group;
    std::string title;
    std::string description;
    std::string progress;
    std::string image_url;
    uint32_t id = 0;
    uint32_t points = 0;
    bool unlocked = false;
};

void set_logger(std::function<void(const std::string&)> log);
bool init(const std::string& version, const std::string& data_dir, const std::string& rom_path,
          ntr::Runtime* rt, bool hold);
void shutdown();
bool enabled();
int status();
void login(const std::string& user, const std::string& password);
void logout();
std::string user();
std::string game_title();
std::string user_agent();
const char* credit();
void frame();
void idle();
void set_hold(bool hold);
std::vector<Notice> drain_notices();
std::vector<Achievement> list();

}  // namespace ra
}  // namespace kq9e