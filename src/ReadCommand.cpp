#include "ReadCommand.h"
#include "ProcessControlBlock.h"

ReadCommand::ReadCommand(int pid, const std::string& var, std::uint64_t address)
    : ICommand(pid, ICommandType::READ), var_(var), address_(address) {}

int ReadCommand::execute(SymbolTable& symbolTable) {
    ProcessControlBlock* parent = getParentProcess();
    if (!parent) {
        return 1;
    }

    std::uint16_t value = 0;
    switch (parent->readMemoryUint16(address_, value)) {
        case MemoryAccessResult::OK:
            // Ignored by the symbol table if `var_` is new and all 32 slots are taken
            symbolTable.setVariable(var_, value);
            return 1;
        case MemoryAccessResult::RETRY:       // page could not be brought in yet; retry next tick
        case MemoryAccessResult::VIOLATION:   // process has been shut down; do not advance
        default:
            return 0;
    }
}
