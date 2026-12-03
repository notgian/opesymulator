#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "ICommand.h"
#include "MemoryManager.h"
#include "SymbolTable.h"

enum class ProcessState {
    READY,
    RUNNING,
    WAITING,
    TERMINATED
};

// Outcome of a READ/WRITE against the process's emulated memory
enum class MemoryAccessResult {
    OK,         // access performed
    RETRY,      // page fault could not be resolved this tick (e.g. every frame pinned); retry the instruction
    VIOLATION   // address outside the process's memory space; the process has been shut down
};

class ProcessControlBlock {
public:
    ProcessControlBlock(int pid,
                        const std::string& name,
                        std::size_t allocatedMemoryBytes = 64,
                        MemoryManager* memoryManager = nullptr);
    virtual ~ProcessControlBlock() = default;

    void addCommand(std::shared_ptr<ICommand> command);
    int executeCurrentCommand(int coreId);
    void jumpLines(int jump);
    bool hasFinished() const;

    // Accessors
    int getPID() const;
    int getProgramCounter() const;
    int getTotalCommands() const;
    const std::string& getCreationTime() const;
    const std::string& getName() const;
    ProcessState getState() const;

    void setState(ProcessState state);
    void setProgramCounter(int pc);

    // Core ID tracking for PRINT logs without consuming a SymbolTable variable slot
    void setCurrentCoreId(int coreId);
    int getCurrentCoreId() const;

    // Memory & Page Table accessors
    std::size_t getAllocatedMemory() const;
    std::size_t getNumPages() const;
    std::vector<PageTableEntry>& getPageTable();
    const std::vector<PageTableEntry>& getPageTable() const;
    SymbolTable& getSymbolTable();

    // Called by MemoryManager when one of this process's pages is evicted to the backing store
    void onPageEvicted(std::size_t virtualPage, std::size_t backingStoreLine);

    // Releases all physical frames and backing store slots owned by this process upon termination
    void releaseMemory();

    // SLEEP support: ticks the process must stay off the CPU (0 = not sleeping)
    void setSleepTicks(int ticks);
    int getSleepTicks() const;
    void clearSleep();

    // ---- Emulated memory access (READ / WRITE instructions) ----
    // Valid addresses are [0, allocated memory); a uint16 occupies 2 bytes, so both bytes must fit.
    // Bytes [0, 64) hold the symbol table segment.
    bool isValidMemoryAddress(std::uint64_t address) const;
    MemoryAccessResult readMemoryUint16(std::uint64_t address, std::uint16_t& outValue);
    MemoryAccessResult writeMemoryUint16(std::uint64_t address, std::uint16_t value);

    // ---- Memory access violation ----
    // Records the time (HH:MM:SS) and offending address and shuts the process down: hasFinished()
    // becomes true, so the CPU worker releases its memory and marks it TERMINATED.
    // Only the first violation is recorded.
    void raiseMemoryAccessViolation(std::uint64_t address);
    bool hasMemoryAccessViolation() const;
    const std::string& getMemoryAccessViolationTime() const;   // valid only if hasMemoryAccessViolation()
    std::uint64_t getMemoryAccessViolationAddress() const;
    // "Process <name> shut down due to memory access violation error that occurred at <HH:MM:SS>. <hex> invalid."
    std::string getMemoryAccessViolationMessage() const;

protected:
    // Hook called on the CPU worker thread right after a violation is recorded
    virtual void onMemoryAccessViolation() {}

private:
    int pid_;
    std::string name_;
    std::string creationTime_;

    std::size_t allocatedMemoryBytes_;
    MemoryManager* memoryManager_ = nullptr;
    std::vector<PageTableEntry> pageTable_;

    // Atomic: written by a CPU worker thread, read by the UI thread (screen -ls)
    std::atomic<ProcessState> state_;
    std::atomic<int> programCounter_;
    std::atomic<int> sleepTicks_{0};
    std::atomic<int> currentCoreId_{-1};

    // Written once on the worker thread before memoryViolation_ is set (release), read after (acquire)
    std::atomic<bool> memoryViolation_{false};
    std::string violationTime_;
    std::uint64_t violationAddress_ = 0;

    std::vector<std::shared_ptr<ICommand>> commandList;
    SymbolTable symbolTable;
};
