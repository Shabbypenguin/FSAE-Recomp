#include "ntr/log_redaction.hpp"

#include <cstdio>

int main() {
    const struct { const char* input; const char* expected; } cases[] = {
        {R"(open C:\Users\First Last\rom.nds: denied)", "open <path>: denied"},
        {R"(failed "D:/My Files/game.nds" at line 37)", R"(failed "<path>" at line 37)"},
        {R"(read \\server\share\user\file)", "read <path>"},
        {"bad '/home/alice/x' and '/Users/bob/y'", "bad '<path>' and '<path>'"},
        {"file /mnt/d/My Files/x\nnext line\n", "file <path>\nnext line\n"},
        {"password=sample, TOKEN: test", "password=<redacted>, TOKEN: <redacted>"},
        {"Authorization: Bearer sample\nok", "Authorization: <redacted>\nok"},
        {"secret=\"two words\" failed", "secret=<redacted> failed"},
        {"runtime.cpp:42: PC=02000000 https://example.org/docs\n", "runtime.cpp:42: PC=02000000 https://example.org/docs\n"},
    };
    for (const auto& c : cases) {
        if (ntr::redact_log_line(c.input) != c.expected) {
            std::fprintf(stderr, "redaction case %td failed\n", &c - cases);
            return 1;
        }
    }
}
