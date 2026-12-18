#pragma once

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace kq9e::logs {

struct TimedLogFile {
    std::string name;
    std::filesystem::file_time_type modified;
};

inline std::vector<std::string> select_log_files_to_prune(
    const std::vector<TimedLogFile>& files, const std::string& current_name, size_t keep_count = 10) {
    std::vector<TimedLogFile> candidates;
    for (const TimedLogFile& file : files) {
        if (file.name.starts_with("log-") && file.name.ends_with(".log"))
            candidates.push_back(file);
    }
    std::sort(candidates.begin(), candidates.end(), [](const TimedLogFile& a, const TimedLogFile& b) {
        if (a.modified != b.modified) return a.modified > b.modified;
        return a.name < b.name;
    });

    std::set<std::string> keep{current_name};
    for (size_t i = 0; i < std::min(keep_count, candidates.size()); ++i)
        keep.insert(candidates[i].name);

    std::vector<std::string> prune;
    for (const TimedLogFile& file : candidates)
        if (!keep.contains(file.name)) prune.push_back(file.name);
    std::sort(prune.begin(), prune.end());
    return prune;
}

}  // namespace kq9e::logs
