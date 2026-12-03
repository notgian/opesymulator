#include "WriteCommand.h"
#include "ProcessControlBlock.h"

WriteCommand::WriteCommand(int pid, std::uint64_t address, const Operand& value)
    : ICommand(pid, ICommandType::WRITE), address_(address), value_(value) {}

int WriteCommand::execute(SymbolTable& symbolTable) {
    ProcessControlBlock* parent = getParentProcess();
    if (!parent) {
        return 1;
    }

    const std::uint16_t value = static_cast<std::uint16_t>(clampUint16(value_.resolve(symbolTable)));

    switch (parent->writeMemoryUint16(address_, value)) {
        case MemoryAccessResult::OK:
            return 1;
        case MemoryAccessResult::RETRY:       // page could not be brought in yet; retry next tick
        case MemoryAccessResult::VIOLATION:   // process has been shut down; do not advance
        default:
            return 0;
    }
}
