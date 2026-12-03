#pragma once

#include "ICommand.h"
#include "Operand.h"
#include "SymbolTable.h"
#include <cstdint>

// WRITE memory_address value - writes a uint16 value (literal or variable) to the (hex) address in
// the process's emulated memory.
// An address outside the process's memory space is an access violation that shuts the process down.
class WriteCommand : public ICommand {
public:
    WriteCommand(int pid, std::uint64_t address, const Operand& value);

    int execute(SymbolTable& symbolTable) override;

private:
    std::uint64_t address_;
    Operand value_;
};
