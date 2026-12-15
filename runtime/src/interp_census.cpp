#include "interp_census.hpp"

#include <algorithm>
#include <array>
#include <iomanip>
#include <limits>
#include <ostream>
#include <tuple>
#include <vector>

namespace ntr {
namespace {
constexpr size_t kTopEntries = 32;

unsigned cpu_index(BusCpu cpu) { return cpu == BusCpu::Arm9 ? 0u : 1u; }
const char* cpu_name(unsigned cpu) { return cpu == 0 ? "ARM9" : "ARM7"; }
} // namespace

void InterpCensus::record_execute(BusCpu cpu, uint32_t entry_pc, uint64_t instructions) {
    Counts& counts = entries_[{cpu, entry_pc}];
    if (counts.calls == std::numeric_limits<uint64_t>::max() ||
        instructions > std::numeric_limits<uint64_t>::max() - counts.instructions) {
        overflow_ = true;
        return;
    }
    ++counts.calls;
    counts.instructions += instructions;
}

uint64_t InterpCensus::distinct(BusCpu cpu) const {
    uint64_t n = 0;
    for (const auto& kv : entries_) if (kv.first.first == cpu) n++;
    return n;
}
uint64_t InterpCensus::calls(BusCpu cpu) const {
    uint64_t n = 0;
    for (const auto& kv : entries_) if (kv.first.first == cpu) n += kv.second.calls;
    return n;
}
uint64_t InterpCensus::instructions(BusCpu cpu) const {
    uint64_t n = 0;
    for (const auto& kv : entries_) if (kv.first.first == cpu) n += kv.second.instructions;
    return n;
}

bool InterpCensus::write_summary(std::ostream& out, std::string& error) const {
    error.clear();
    if (overflow_) {
        error = "interpreter census counter overflow";
        return false;
    }
    if (!out) {
        error = "interpreter census output stream is not writable";
        return false;
    }

    struct Row {
        uint32_t pc;
        Counts counts;
    };
    std::array<std::vector<Row>, 2> rows;
    std::array<uint64_t, 2> calls{}, instructions{};
    for (const auto& [key, counts] : entries_) {
        const auto [cpu, pc] = key;
        const unsigned index = cpu_index(cpu);
        if (counts.calls > std::numeric_limits<uint64_t>::max() - calls[index] ||
            counts.instructions > std::numeric_limits<uint64_t>::max() - instructions[index]) {
            error = "interpreter census total overflow";
            return false;
        }
        calls[index] += counts.calls;
        instructions[index] += counts.instructions;
        rows[index].push_back({pc, counts});
    }

    out << "NTR_INTERP_CENSUS v1\n";
    for (unsigned cpu = 0; cpu < 2; ++cpu) {
        auto& cpu_rows = rows[cpu];
        std::sort(cpu_rows.begin(), cpu_rows.end(), [](const Row& a, const Row& b) {
            if (a.counts.instructions != b.counts.instructions)
                return a.counts.instructions > b.counts.instructions;
            return a.pc < b.pc;
        });
        const size_t top_count = std::min(kTopEntries, cpu_rows.size());
        uint64_t top_instructions = 0;
        for (size_t i = 0; i < top_count; ++i) {
            if (cpu_rows[i].counts.instructions > std::numeric_limits<uint64_t>::max() - top_instructions) {
                error = "interpreter census top-32 overflow";
                return false;
            }
            top_instructions += cpu_rows[i].counts.instructions;
        }
        const double fraction = instructions[cpu] == 0 ? 0.0 :
            static_cast<double>(top_instructions) / static_cast<double>(instructions[cpu]);
        out << "cpu=" << cpu_name(cpu) << " execute_calls=" << calls[cpu]
            << " total_instructions=" << instructions[cpu]
            << " distinct_entry_addresses=" << cpu_rows.size()
            << " top32_instructions=" << top_instructions << " top32_fraction="
            << std::fixed << std::setprecision(6) << fraction << '\n';
        for (size_t i = 0; i < top_count; ++i)
            out << "entry cpu=" << cpu_name(cpu) << " pc=" << std::hex << std::setw(8)
                << std::setfill('0') << cpu_rows[i].pc << std::dec << std::setfill(' ')
                << " calls=" << cpu_rows[i].counts.calls
                << " instructions=" << cpu_rows[i].counts.instructions << '\n';
    }
    if (!out) {
        error = "failed writing interpreter census summary";
        return false;
    }
    return true;
}

} // namespace ntr
