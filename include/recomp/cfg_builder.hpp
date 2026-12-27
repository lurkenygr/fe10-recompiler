#pragma once

#include "recomp/types.hpp"
#include "recomp/ppc_decoder.hpp"
#include <map>
#include <set>
#include <string>
#include <vector>

namespace recomp {

struct BasicBlock {
    uint32_t start_addr = 0;
    uint32_t end_addr = 0; // exclusive
    std::vector<DecodedInsn> insns;
    std::vector<uint32_t> successors;
    std::vector<uint32_t> predecessors;

    bool ends_with_return = false;
    bool ends_with_tail_call = false;
    uint32_t tail_call_target = 0;
    bool ends_with_indirect_jump = false;
};

struct JumpTable {
    uint32_t branch_addr = 0;
    uint32_t table_addr = 0;
    std::vector<uint32_t> targets;
};

struct FunctionCFG {
    uint32_t entry_addr = 0;
    uint32_t end_addr = 0;
    std::string name;
    bool from_symbol_map = false;
    std::map<uint32_t, BasicBlock> blocks;
    std::vector<JumpTable> jump_tables;
    std::set<uint32_t> direct_callees;
    uint32_t instruction_count = 0;
    bool has_unresolved_indirect = false;
};

struct ProgramCFG {
    std::map<uint32_t, FunctionCFG> functions;
    std::set<uint32_t> jump_table_addresses;
    size_t total_basic_blocks = 0;
    size_t total_instructions = 0;
    size_t total_jump_tables = 0;
    size_t unresolved_indirect_jumps = 0;
    size_t invalid_instructions = 0;
};

struct CfgOptions {
    bool enable_prologue_scan = true;
    bool enable_vtable_scan = true;
    bool enable_jump_table_recovery = true;
    uint32_t max_insns_per_function = 32768;
};

class CfgBuilder {
public:
    static bool build(const LoadedBinary& binary,
                      const CfgOptions& opts,
                      ProgramCFG& out_cfg,
                      const LogCallback& log = {},
                      const ProgressCallback& progress = {});

    static std::string sanitize_c_identifier(const std::string& raw_name, uint32_t addr);
};

} // namespace recomp
