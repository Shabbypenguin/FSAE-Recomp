#pragma once

#include "bus_census.hpp"

#include <cstdint>
#include <iosfwd>
#include <map>
#include <string>

namespace ntr {

class InterpCensus {
  public:
    void record_execute(BusCpu cpu, uint32_t entry_pc, uint64_t instructions);
    bool write_summary(std::ostream& out, std::string& error) const;
    uint64_t distinct(BusCpu cpu) const;
    uint64_t calls(BusCpu cpu) const;
    uint64_t instructions(BusCpu cpu) const;

  private:
    struct Counts {
        uint64_t calls = 0;
        uint64_t instructions = 0;
    };

    using Key = std::pair<BusCpu, uint32_t>;
    std::map<Key, Counts> entries_;
    bool overflow_ = false;
};

} // namespace ntr
