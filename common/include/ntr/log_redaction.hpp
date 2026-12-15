#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace ntr {

inline std::string redact_log_line(std::string line) {
    auto lower = [](unsigned char c) { return char(std::tolower(c)); };
    for (size_t i = 0; i < line.size(); ++i) {
        if ((std::isalpha(static_cast<unsigned char>(line[i])) || line[i] == '_') &&
            (i == 0 || !(std::isalnum(static_cast<unsigned char>(line[i - 1])) || line[i - 1] == '_'))) {
            size_t end = i;
            while (end < line.size() &&
                   (std::isalnum(static_cast<unsigned char>(line[end])) || line[end] == '_' || line[end] == '-'))
                ++end;
            std::string key = line.substr(i, end - i);
            std::transform(key.begin(), key.end(), key.begin(), lower);
            const bool sensitive = key == "password" || key == "passwd" || key == "token" ||
                                   key == "secret" || key == "authorization" || key == "api_key" ||
                                   key == "access_token" || key == "refresh_token";
            size_t value = end;
            while (value < line.size() && (line[value] == ' ' || line[value] == '\t')) ++value;
            if (sensitive && value < line.size() && (line[value] == '=' || line[value] == ':')) {
                ++value;
                while (value < line.size() && (line[value] == ' ' || line[value] == '\t')) ++value;
                size_t stop = line.find_first_of("\r\n", value);
                if (key != "authorization" && value < line.size()) {
                    if (line[value] == '"' || line[value] == '\'') {
                        const auto quote = line.find(line[value], value + 1);
                        if (quote < stop) stop = quote + 1;
                    } else {
                        stop = line.find_first_of(" \t\r\n,;)", value);
                    }
                }
                line.replace(value, stop - value, "<redacted>");
                i = value + 10;
            } else {
                i = end ? end - 1 : end;
            }
        }
    }
    for (size_t i = 0; i + 2 < line.size(); ++i) {
        const bool drive_path = std::isalpha(static_cast<unsigned char>(line[i])) &&
                                line[i + 1] == ':' && (line[i + 2] == '\\' || line[i + 2] == '/') &&
                                (i == 0 || !std::isalnum(static_cast<unsigned char>(line[i - 1])));
        const bool unc_path = line[i] == '\\' && line[i + 1] == '\\';
        const bool unix_path = line[i] == '/' && !std::isspace(static_cast<unsigned char>(line[i + 1])) &&
                               (i == 0 || std::string_view(" \t\r\n\"'([=").find(line[i - 1]) != std::string_view::npos ||
                                line.compare(i, 6, "/home/") == 0 || line.compare(i, 7, "/Users/") == 0 ||
                                line.compare(i, 5, "/mnt/") == 0);
        if (drive_path || unc_path || unix_path) {
            // Unquoted paths can contain spaces. Prefer dropping ambiguous text to leaking a name.
            size_t stop = line.find_first_of("\r\n", i);
            if (i && (line[i - 1] == '"' || line[i - 1] == '\''))
                stop = std::min(stop, line.find(line[i - 1], i));
            else
                stop = std::min(stop, line.find(": ", i));
            line.replace(i, stop - i, "<path>");
            i += 5;
        }
    }
    return line;
}

}  // namespace ntr
