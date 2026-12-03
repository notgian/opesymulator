#pragma once

#include "ICommand.h"
#include "SymbolTable.h"
#include <cstdint>
#include <string>

// READ var memory_address - reads the uint16 value stored at the (hex) address in the process's
// emulated memory and stores it in `var`. An uninitialized memory block reads as 0.
// An address outside the process's memory space is an access violation that shuts the process down.
class ReadCommand : public ICommand {
public:
    ReadCommand(int pid, const std::string& var, std::uint64_t address);

    int execute(SymbolTable& symbolTable) override;

private:
    std::string var_;
    std::uint64_t address_;
};
