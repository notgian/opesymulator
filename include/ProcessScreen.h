#pragma once

#include "ProcessControlBlock.h"
#include "ConsoleScreen.h"
#include "CommandInterpreter.h"
#include <atomic>
#include <vector>
#include <string>
#include <functional>

class ProcessScreen : public ProcessControlBlock, public ConsoleScreen {
public:
    using OnExitCallback = std::function<void()>;

    ProcessScreen(int pid,
                      const std::string& name,
                      int row,
                      int col,
                      int width,
                      int height,
                      std::size_t allocatedMemoryBytes = 64,
                      MemoryManager* memoryManager = nullptr,
                      const std::string& prompt = "cmd> ");

    void appendLogs(std::string& printContent);
    void printLogs();

    // Input handling functions
    void handleKeyPress(char key) override;
    void handleBackspace() override;
    void handleEnter() override;

    void setOnExit(OnExitCallback callback);

    // Prints "Process <name> shut down due to memory access violation error that occurred at
    // <HH:MM:SS>. <hex address> invalid." on this process screen. Call from the UI thread.
    void printMemoryAccessViolation();

    // Called by the UI thread each frame: prints any memory access violation that a CPU worker
    // reported since the last call (screens are only ever drawn/modified on the UI thread).
    void flushPendingNotices();

protected:
    // Runs on the CPU worker thread; only flags the notice so the UI thread prints it
    void onMemoryAccessViolation() override;

private:
    void refreshDisplay() override;

    std::vector<std::string> logs_;

    CommandInterpreter interpreter_;
    OnExitCallback onExitCallback_;

    std::atomic<bool> pendingViolationNotice_{false};
};
