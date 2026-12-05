#include "Kernel.h"
#include "PrintCommand.h"
#include "AddCommand.h"
#include "ProcessControlBlock.h"
#include "ReadCommand.h"
#include "WriteCommand.h"
#include "DeclareCommand.h"
#include "SubtractCommand.h"
#include "SleepCommand.h"
#include "MemoryAddress.h"
#include "ProcessScreen.h"
#include "Operand.h"
#include "Config.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <random>
#include <conio.h>
#include <string>
#include <windows.h>
#include <vector>
#include <sstream>

namespace {

    constexpr const char* REPORT_FILE_PATH = "csopesy-log.txt";

    // Strips leading and trailing spaces from a command argument
    std::string trimSpaces(const std::string& text) {
        size_t begin = text.find_first_not_of(' ');
        if (begin == std::string::npos) return "";
        size_t end = text.find_last_not_of(' ');
        return text.substr(begin, end - begin + 1);
    }

    bool parseMemorySizeArg(const std::string& token, std::size_t& outBytes) {
        if (token.empty()) return false;
        std::uint64_t val = 0;
        for (char c : token) {
            if (c < '0' || c > '9') return false;
            val = val * 10 + static_cast<std::uint64_t>(c - '0');
            if (val > MAX_MEM_RANGE) return false;
        }
        if (!isValidMemoryPowerOfTwo(val)) return false;
        outBytes = static_cast<std::size_t>(val);
        return true;
    }

    // ---- 'screen -c' instruction parsing ----

    constexpr std::size_t MIN_CUSTOM_INSTRUCTIONS = 1;
    constexpr std::size_t MAX_CUSTOM_INSTRUCTIONS = 50;
    constexpr int UINT8_MAX_VALUE = 255;

    bool isVariableName(const std::string& token) {
        if (token.empty()) return false;
        if (!std::isalpha(static_cast<unsigned char>(token[0])) && token[0] != '_') return false;
        for (char c : token) {
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return false;
        }
        return true;
    }

    // Parses a decimal literal, clamping anything above maxValue
    bool parseLiteral(const std::string& token, int maxValue, int& outValue) {
        if (token.empty()) return false;
        long long val = 0;
        for (char c : token) {
            if (c < '0' || c > '9') return false;
            val = std::min<long long>(val * 10 + (c - '0'), maxValue);
        }
        outValue = static_cast<int>(val);
        return true;
    }

    std::optional<Operand> parseOperand(const std::string& token) {
        int value = 0;
        if (parseLiteral(token, UINT16_MAX_VALUE, value)) return Operand::literal(value);
        if (isVariableName(token)) return Operand::variable(token);
        return std::nullopt;
    }

    // Removes the outer quotes around the instruction list and turns \" into "
    std::string unquoteInstructions(const std::string& text) {
        std::string result;
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '"') continue;
            result.push_back(text[i]);
        }
        result = trimSpaces(result);
        if (result.size() >= 2 && result.front() == '"' && result.back() == '"') {
            result = result.substr(1, result.size() - 2);
        }
        return result;
    }

    // Splits on semicolons, except ones inside a PRINT string
    std::vector<std::string> splitInstructions(const std::string& text) {
        std::vector<std::string> parts;
        std::string current;
        bool inString = false;

        for (char c : text) {
            if (c == '"') inString = !inString;
            if (c == ';' && !inString) {
                parts.push_back(trimSpaces(current));
                current.clear();
            } else {
                current.push_back(c);
            }
        }

        // A trailing semicolon does not count as an extra instruction
        std::string last = trimSpaces(current);
        if (!last.empty()) parts.push_back(last);
        return parts;
    }

    // PRINT("msg"), PRINT("msg" + var) or PRINT(var)
    std::shared_ptr<ICommand> parsePrint(int pid, const std::string& body) {
        if (isVariableName(body)) return std::make_shared<PrintCommand>(pid, "", body);
        if (body.empty() || body.front() != '"') return nullptr;

        std::size_t closingQuote = body.find('"', 1);
        if (closingQuote == std::string::npos) return nullptr;

        std::string message = body.substr(1, closingQuote - 1);
        std::string rest = trimSpaces(body.substr(closingQuote + 1));
        if (rest.empty()) return std::make_shared<PrintCommand>(pid, message);
        if (rest.front() != '+') return nullptr;

        std::string varName = trimSpaces(rest.substr(1));
        if (!isVariableName(varName)) return nullptr;
        return std::make_shared<PrintCommand>(pid, message, varName);
    }

    // Accepts both "ADD x y 1" and "ADD(x, y, 1)". Returns nullptr if the instruction is malformed.
    std::shared_ptr<ICommand> parseInstruction(int pid, const std::string& text) {
        std::size_t opcodeEnd = 0;
        while (opcodeEnd < text.size() && std::isalpha(static_cast<unsigned char>(text[opcodeEnd]))) {
            ++opcodeEnd;
        }

        std::string opcode = text.substr(0, opcodeEnd);
        for (char& c : opcode) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }

        std::string body = trimSpaces(text.substr(opcodeEnd));
        if (body.size() >= 2 && body.front() == '(' && body.back() == ')') {
            body = trimSpaces(body.substr(1, body.size() - 2));
        }

        if (opcode == "PRINT") return parsePrint(pid, body);

        std::replace(body.begin(), body.end(), ',', ' ');
        std::istringstream iss(body);
        std::vector<std::string> args;
        for (std::string token; iss >> token;) {
            args.push_back(token);
        }

        if (opcode == "DECLARE") {
            int value = 0;
            if (args.size() != 2 || !isVariableName(args[0]) ||
                !parseLiteral(args[1], UINT16_MAX_VALUE, value)) return nullptr;
            return std::make_shared<DeclareCommand>(pid, args[0], value);
        }

        if (opcode == "ADD" || opcode == "SUBTRACT") {
            if (args.size() != 3 || !isVariableName(args[0])) return nullptr;
            std::optional<Operand> lhs = parseOperand(args[1]);
            std::optional<Operand> rhs = parseOperand(args[2]);
            if (!lhs || !rhs) return nullptr;
            if (opcode == "ADD") return std::make_shared<AddCommand>(pid, args[0], *lhs, *rhs);
            return std::make_shared<SubtractCommand>(pid, args[0], *lhs, *rhs);
        }

        if (opcode == "READ") {
            std::uint64_t address = 0;
            if (args.size() != 2 || !isVariableName(args[0]) ||
                !parseHexAddress(args[1], address)) return nullptr;
            return std::make_shared<ReadCommand>(pid, args[0], address);
        }

        if (opcode == "WRITE") {
            std::uint64_t address = 0;
            if (args.size() != 2 || !parseHexAddress(args[0], address)) return nullptr;
            std::optional<Operand> value = parseOperand(args[1]);
            if (!value) return nullptr;
            return std::make_shared<WriteCommand>(pid, address, *value);
        }

        if (opcode == "SLEEP") {
            int ticks = 0;
            if (args.size() != 1 || !parseLiteral(args[0], UINT8_MAX_VALUE, ticks)) return nullptr;
            return std::make_shared<SleepCommand>(pid, static_cast<std::uint8_t>(ticks));
        }

        return nullptr;
    }

    // Returns false if there are not 1-50 instructions or any of them is malformed
    bool parseInstructionList(int pid, const std::string& text, std::vector<std::shared_ptr<ICommand>>& outCommands) {
        std::vector<std::string> parts = splitInstructions(text);
        if (parts.size() < MIN_CUSTOM_INSTRUCTIONS || parts.size() > MAX_CUSTOM_INSTRUCTIONS) {
            return false;
        }

        outCommands.clear();
        for (const std::string& part : parts) {
            std::shared_ptr<ICommand> command = parseInstruction(pid, part);
            if (!command) return false;
            outCommands.push_back(command);
        }
        return true;
    }
}

Kernel::Kernel(int screenWidth, int screenHeight)
: mainDisplay_(screenWidth, screenHeight),
consoleScreen_(0, 0, screenWidth, screenHeight, "Command> "),
screenWidth_(screenWidth),
screenHeight_(screenHeight),
activeScreen_(nullptr),
running_(true) {

    printWelcome();
    consoleScreen_.print("Type 'help' to see the available commands.");

    // Wire up the command submission callback to the interpreter
    consoleScreen_.setOnCommandSubmitted([this](const std::string& commandText) {
        CommandResult result = interpreter_.executeCommand(commandText);

        // Print outputs back to the console screen
        consoleScreen_.printLines(result.output);

        // Handle system level command statuses
        switch (result.status) {
            case CommandStatus::EXIT_REQUESTED:
                running_ = false;
                break;
            case CommandStatus::CLEAR_HISTORY:
                consoleScreen_.clearHistory();
                break;
            case CommandStatus::SUCCESS:
            case CommandStatus::NOT_FOUND:
            case CommandStatus::CMD_ERROR:
                break;
        }
    });
}

void Kernel::onInitialization() {
    // Initialize emulated physical memory and demand-paging memory manager
    physicalMemory_ = std::make_unique<PhysicalMemory>(
        static_cast<std::size_t>(emulatorConfig_.getMaxMemOverall()),
        static_cast<std::size_t>(emulatorConfig_.getMemPerFrame())
    );

    memoryManager_ = std::make_unique<MemoryManager>(
        *physicalMemory_,
        MemoryManager::DEFAULT_BACKING_STORE_PATH,
        PageReplacementPolicy::FIFO
    );

    memoryManager_->setEvictionNotifier([this](int victimPid, std::size_t victimVirtualPage, std::size_t backingStoreLine) {
        if (auto victim = findProcessByPid(victimPid)) {
            victim->onPageEvicted(victimVirtualPage, backingStoreLine);
        }
    });

    // Initialize the cpu and scheduler
    cpu_ = std::make_unique<CPU>(emulatorConfig_.getNumCpu(), emulatorConfig_.getDelaysPerExec(), *this);
    scheduler_ = std::make_unique<Scheduler>(emulatorConfig_.getScheduler(), emulatorConfig_.getQuantumCycles());

    // A process that executes SLEEP leaves its core and waits in the scheduler's sleep list
    cpu_->setOnSleep([this](std::shared_ptr<ProcessControlBlock> pcb) {
        scheduler_->addSleepingProcess(pcb);
    });

    // Round robin: a process whose quantum expired goes to the back of the ready queue
    cpu_->setOnPreempt([this](std::shared_ptr<ProcessControlBlock> pcb) {
        scheduleProcess(pcb);
        // scheduler_->addProcess(pcb);
    });

    // A core that frees up takes the next ready process itself (no wait for the scheduler thread)
    cpu_->setPullNext([this]() {
        return scheduler_->popReady();
    });

    // Register commands which only become available on initialization

    // 'screen -ls' prints the CPU utilization and the running / finished process lists
    auto screenLs = [this](const std::string& args) {
        return CommandResult{CommandStatus::SUCCESS, buildUtilizationReport()};
    };
    interpreter_.registerCommand("screen -ls", screenLs);
    interpreter_.registerCommand("screen-ls", screenLs);   // spelling used in the test instructions

    // 'screen -s' creates a new process
    interpreter_.registerCommand("screen -s", [this](const std::string& args) {
            std::istringstream iss(args);
            std::string procName, memToken, extra;
            if (!(iss >> procName)) {
                return CommandResult{CommandStatus::CMD_ERROR, {"Usage: screen -s <process_name> <process_memory_size>"}};
            }
            if (!(iss >> memToken) || (iss >> extra)) {
                return CommandResult{CommandStatus::CMD_ERROR, {"invalid memory allocation"}};
            }

            std::size_t memSize = 0;
            if (!parseMemorySizeArg(memToken, memSize) || !canAllocateProcessMemory(memSize)) {
                return CommandResult{CommandStatus::CMD_ERROR, {"invalid memory allocation"}};
            }

            if (findProcess(procName)) {
                return CommandResult{CommandStatus::CMD_ERROR, {"Process " + procName + " already exists."}};
            }

            std::shared_ptr<ProcessScreen> process = createProcess(procName, memSize);
            if (!process) {
                return CommandResult{CommandStatus::CMD_ERROR, {"invalid memory allocation"}};
            }

            generateInstructions(*process);
            registerProcess(process);
            scheduleProcess(process);

            return CommandResult{CommandStatus::SUCCESS, {"Process '" + procName + "' created!"}};
        });

    // 'screen -c' creates a new process that runs the given 1-50 semicolon-separated instructions
    interpreter_.registerCommand("screen -c", [this](const std::string& args) {
            std::istringstream iss(args);
            std::string procName, memToken, instructionText;
            if (!(iss >> procName)) {
                return CommandResult{CommandStatus::CMD_ERROR, {"Usage: screen -c <process_name> <process_memory_size> \"<instructions>\""}};
            }
            if (!(iss >> memToken)) {
                return CommandResult{CommandStatus::CMD_ERROR, {"invalid memory allocation"}};
            }
            std::getline(iss, instructionText);
            instructionText = unquoteInstructions(instructionText);

            std::size_t memSize = 0;
            if (!parseMemorySizeArg(memToken, memSize) || !canAllocateProcessMemory(memSize)) {
                return CommandResult{CommandStatus::CMD_ERROR, {"invalid memory allocation"}};
            }

            // Checked before the process is created so a bad command does not use up a PID
            std::vector<std::shared_ptr<ICommand>> commands;
            if (!parseInstructionList(0, instructionText, commands)) {
                return CommandResult{CommandStatus::CMD_ERROR, {"invalid command"}};
            }

            if (findProcess(procName)) {
                return CommandResult{CommandStatus::CMD_ERROR, {"Process " + procName + " already exists."}};
            }

            std::shared_ptr<ProcessScreen> process = createProcess(procName, memSize);
            if (!process) {
                return CommandResult{CommandStatus::CMD_ERROR, {"invalid memory allocation"}};
            }

            parseInstructionList(process->getPID(), instructionText, commands);
            for (const auto& command : commands) {
                process->addCommand(command);
            }

            registerProcess(process);
            scheduleProcess(process);

            return CommandResult{CommandStatus::SUCCESS, {"Process '" + procName + "' created!"}};
        });

    // 'screen -r' reattaches to a process that has not finished yet
    interpreter_.registerCommand("screen -r", [this](const std::string& args) {
        std::string procName = trimSpaces(args);
        if (procName.empty()) {
            return CommandResult{CommandStatus::CMD_ERROR, {"Usage: screen -r <process_name>"}};
        }

        std::shared_ptr<ProcessScreen> process = findProcess(procName);

        // Some of the test cases appear to want us to be able to access processes that are finished now or see their logs.
        // I will only comment this out in case we need to revert this behavior
        // if (!process || process->getState() == ProcessState::TERMINATED) {
        //     if (process->hasMemoryAccessViolation())
        //         return CommandResult{CommandStatus::CMD_ERROR, {process->getMemoryAccessViolationMessage()}};
        //     else
        //         return CommandResult{CommandStatus::CMD_ERROR, {"Process " + procName + " not found."}};
        // }
        if (process->hasMemoryAccessViolation()) {
            return CommandResult{CommandStatus::CMD_ERROR, {process->getMemoryAccessViolationMessage()}};
        }

        attachScreen(process);
        return CommandResult{CommandStatus::SUCCESS, {}};
    });

    interpreter_.registerCommand("screen", [this](const std::string& args) {
        return CommandResult{CommandStatus::CMD_ERROR, {"Usage: screen -ls OR screen -s <process_name> OR screen -r <process_name>"}};
    }, "  screen           - lists processes (-ls), creates (-s <name>) or reattaches (-r <name>)" );

    auto startDummyProcs = [this](const std::string& args) {
        cpu_->setGenerateDummyProcs(true);
        return CommandResult{CommandStatus::SUCCESS, {"Started generating dummy processes"}};
    };
    interpreter_.registerCommand("scheduler-start", startDummyProcs,
        "  scheduler-start  - starts generating dummy processes" );
    interpreter_.registerCommand("scheduler-test", startDummyProcs);   // old name, kept as alias

    interpreter_.registerCommand("scheduler-stop", [this](const std::string& args) {
        cpu_->setGenerateDummyProcs(false);
        return CommandResult{CommandStatus::SUCCESS, {"Stopped generating dummy processes"}};
    }, "  scheduler-stop   - stops generating dummy processes" );

    // 'report-util' saves the same report as 'screen -ls' into csopesy-log.txt
    interpreter_.registerCommand("report-util", [this](const std::string& args) {
        std::ofstream reportFile(REPORT_FILE_PATH);
        if (!reportFile.is_open()) {
            return CommandResult{CommandStatus::CMD_ERROR, {"Report Error: could not write to " + std::string(REPORT_FILE_PATH)}};
        }

        for (const std::string& line : buildUtilizationReport()) {
            reportFile << line << "\n";
        }
        reportFile.close();

        // Show the full path so the file is easy to find
        char fullPath[MAX_PATH];
        std::string reportPath = GetFullPathNameA(REPORT_FILE_PATH, MAX_PATH, fullPath, nullptr) > 0
            ? fullPath
            : REPORT_FILE_PATH;

        return CommandResult{CommandStatus::SUCCESS, {"Report generated at " + reportPath + "!"}};
    }, "  report-util      - saves the CPU utilization report to csopesy-log.txt" );

    interpreter_.registerCommand("process-smi", [this](const std::string& args) {
        return CommandResult{CommandStatus::SUCCESS, buildProcessSmiReport()};
    }, "  process-smi      - displays memory utilization and running process memory usage");

    interpreter_.registerCommand("vmstat", [this](const std::string& args) {
        return CommandResult{CommandStatus::SUCCESS, buildVmstatReport()};
    }, "  vmstat           - displays detailed memory, paging, and CPU tick statistics");

    // Multi-threaded execution: 1 scheduler thread + 1 worker thread per core.
    // Everything is queued now (first-come-first-serve order = screen_01 first).
    for (const auto& pcb : allProcesses_) {
        scheduleProcess(pcb);
        // scheduler_->addProcess(pcb);
    }

    cpu_->start();
    scheduler_->start(*cpu_);
}

void Kernel::run() {
    clearScreen();
    allProcesses_.clear();

    // Register Initialize command
    interpreter_.registerCommand("initialize", [this](const std::string& args) {
        // Relative to the working directory (the project folder when run through VSCode or build.bat)
        std::string configPath = Config::DEFAULT_PATH;
        std::vector<std::string> message;
        bool initSuccess = false;

        ConfigLoadStatus configStatus = emulatorConfig_.load(configPath);

        switch (configStatus) {
            case ConfigLoadStatus::Reinitialization:
                message.push_back("Initialization Error: config already initialized.");
                break;
            case ConfigLoadStatus::FileNotFound:
                message.push_back("Initialization Error: config " + configPath + " not found.");
                break;
            case ConfigLoadStatus::InvalidValue:
                message.push_back("Initialization Error: Attribute(s) with invalid value(s)");
                break;
            case ConfigLoadStatus::MissingAttribute:
                message.push_back("Initialization Error: missing attribute(s)");
                break;
            case ConfigLoadStatus::Success:
                message.push_back("Emulator successfully initialized.");
                initSuccess = true;
                break;

        }

        if (!initSuccess) {
            return CommandResult{CommandStatus::CMD_ERROR, message};
        }

        onInitialization();
        return CommandResult{CommandStatus::SUCCESS, message};
    }, "  initialize       - initializes the emulator configuration" );

    // ---------------------------------------------------------------------

    // Main (UI) thread: keyboard input + rendering only
    while (running_) {
        std::shared_ptr<ConsoleScreen> active = activeScreen_;
        ConsoleScreen* currentScreen = active
            ? static_cast<ConsoleScreen*>(active.get())
            : static_cast<ConsoleScreen*>(&consoleScreen_);

        while (_kbhit()) {
            int intercepted = _getch();

            switch (intercepted) {
                case '\r': // Enter
                    currentScreen->handleEnter();
                    break;
                case '\b': // Backspace
                case 127:  // DEL
                    currentScreen->handleBackspace();
                    break;
                case 0:
                case 224:
                    if (_kbhit()) {
                        currentScreen->handleSpecial(_getch());
                    }
                    break;
                default:
                    if (intercepted >= 32 && intercepted < 127) {
                        currentScreen->handleKeyPress(static_cast<char>(intercepted));
                    }
                    break;
            }
        }

        // Print any memory access violation reported by a CPU worker onto the attached process screen
        if (auto processScreen = std::dynamic_pointer_cast<ProcessScreen>(active)) {
            processScreen->flushPendingNotices();
        }

        // Update display buffer and render
        mainDisplay_.update(*currentScreen);
        mainDisplay_.draw();
        mainDisplay_.clearBuffer();

        // Brief pause to prevent 100% CPU usage
        Sleep(10);
    }

    // Shut the scheduler thread and the core worker threads down cleanly
    if (scheduler_) scheduler_->stop();
    if (cpu_) cpu_->stop();
}

void Kernel::registerProcess(const std::shared_ptr<ProcessScreen>& process) {
    std::lock_guard<std::mutex> lock(processesMutex_);
    allProcesses_.push_back(process);
    processNames_.insert(process->getName());
}

bool Kernel::processNameTaken(const std::string& name) {
    std::lock_guard<std::mutex> lock(processesMutex_);
    return processNames_.count(name) > 0;
}

// Gives the process a random number of instructions between min-ins and max-ins.
// Each instruction is picked at random from:
//   PRINT("Value from: " + x), ADD(x, x, 1-10), WRITE <addr> x, READ y <addr>
// READ/WRITE addresses are random, 2-byte aligned and always inside the process's own memory, so
// generated processes do not hit access violations. They skip the 64-byte symbol table segment
// when the process has room beyond it.
void Kernel::generateInstructions(ProcessScreen& process,
                                  std::optional<int> minIns,
                                  std::optional<int> maxIns) {
    static std::mt19937_64 rng(std::random_device{}());

    int effectiveMin = minIns.value_or(emulatorConfig_.getMinIns());
    int effectiveMax = maxIns.value_or(emulatorConfig_.getMaxIns());

    if (effectiveMax < effectiveMin) {
        throw std::runtime_error(
            "Maximum instruction cannot be less than minimum instructions"
        );
    }

    std::uniform_int_distribution<std::uint64_t> countDist(
        effectiveMin, effectiveMax
    );

    enum GeneratedInstruction { GEN_PRINT, GEN_ADD, GEN_WRITE, GEN_READ, GEN_COUNT };
    std::uniform_int_distribution<int> typeDist(0, GEN_COUNT - 1);
    std::uniform_int_distribution<int> addDist(1, 10);

    // Address range for READ/WRITE, in 2-byte (uint16) units
    const std::uint64_t memSize = static_cast<std::uint64_t>(process.getAllocatedMemory());
    const std::uint64_t varSize = SymbolTable::VARIABLE_SIZE_BYTES;
    const std::uint64_t segmentSize = SymbolTable::SEGMENT_SIZE_BYTES;
    // Past the symbol table if possible; otherwise past the slots of x and y (bytes 0-3)
    const std::uint64_t lowestAddress = memSize > segmentSize ? segmentSize : 2 * varSize;
    const std::uint64_t highestAddress = memSize - varSize;
    std::uniform_int_distribution<std::uint64_t> addressDist(
        lowestAddress / varSize, highestAddress / varSize
    );

    std::uint64_t instructionCount = countDist(rng);

    for (std::uint64_t i = 0; i < instructionCount; ++i) {
        switch (typeDist(rng)) {
            case GEN_PRINT:
                process.addCommand(
                    std::make_shared<PrintCommand>(process.getPID(), "Value from: ", "x")
                );
                break;

            case GEN_ADD:
                process.addCommand(
                    std::make_shared<AddCommand>(
                        process.getPID(),
                        "x",
                        Operand::variable("x"),
                        Operand::literal(addDist(rng))
                    )
                );
                break;

            case GEN_WRITE:
                process.addCommand(
                    std::make_shared<WriteCommand>(
                        process.getPID(),
                        addressDist(rng) * varSize,
                        Operand::variable("x")
                    )
                );
                break;

            case GEN_READ:
            default:
                process.addCommand(
                    std::make_shared<ReadCommand>(
                        process.getPID(),
                        "y",
                        addressDist(rng) * varSize
                    )
                );
                break;
        }
    }
}

std::shared_ptr<ProcessScreen> Kernel::findProcess(const std::string& name) {
    std::lock_guard<std::mutex> lock(processesMutex_);
    for (const auto& pcb : allProcesses_) {
        if (pcb->getName() == name) {
            return std::dynamic_pointer_cast<ProcessScreen>(pcb);
        }
    }
    return nullptr;
}

void Kernel::attachScreen(const std::shared_ptr<ProcessScreen>& process) {
    activeScreen_ = process;
}

std::vector<std::string> Kernel::buildUtilizationReport() {
    const std::string separator(38, '-');
    char buf[160];
    std::vector<std::string> out;

    std::vector<RunningEntry> running = cpu_->getRunningProcesses();
    int coresTotal = cpu_->getNumCores();
    int coresUsed = static_cast<int>(running.size());
    int utilization = coresTotal > 0 ? (coresUsed * 100) / coresTotal : 0;

    out.push_back("CPU utilization: " + std::to_string(utilization) + "%");
    out.push_back("Cores used: " + std::to_string(coresUsed));
    out.push_back("Cores available: " + std::to_string(coresTotal - coresUsed));
    out.push_back("");
    out.push_back(separator);

    // ---- Running processes (one per busy core) ----
    out.push_back("Running processes:");
    for (const auto& entry : running) {
        const auto& p = entry.process;
        std::snprintf(buf, sizeof(buf), "%-12s (%s)    Core: %d   %d / %d",
                p->getName().c_str(), p->getCreationTime().c_str(), entry.coreId,
                p->getProgramCounter(), p->getTotalCommands());
        out.push_back(buf);
    }

    out.push_back("");

    // ---- Finished processes ----
    std::vector<std::shared_ptr<ProcessControlBlock>> processes;
    {
        std::lock_guard<std::mutex> lock(processesMutex_);
        processes = allProcesses_;
    }

    out.push_back("Finished/Terminated processes:");
    for (const auto& p : processes) {
        if (p->getState() != ProcessState::TERMINATED) continue;
        std::snprintf(buf, sizeof(buf), "%-12s (%s)    Finished   %d / %d",
                p->getName().c_str(), p->getCreationTime().c_str(),
                p->getProgramCounter(), p->getTotalCommands());
        out.push_back(buf);
    }

    out.push_back(separator);

    return out;
}

std::vector<std::string> Kernel::buildProcessSmiReport() {
    const std::string dashLine(58, '-');
    const std::string eqLine(58, '=');
    std::vector<std::string> out;

    const std::vector<RunningEntry> running = cpu_->getRunningProcesses();
    const int coresTotal = cpu_->getNumCores();
    const int coresUsed = static_cast<int>(running.size());
    const int cpuUtil = coresTotal > 0 ? (coresUsed * 100) / coresTotal : 0;

    const MemoryStatsSnapshot memStats = memoryManager_->getStats();
    const std::size_t memUtil = memStats.totalMemoryBytes > 0
        ? (memStats.usedMemoryBytes * 100) / memStats.totalMemoryBytes
        : 0;

    out.push_back(dashLine);
    out.push_back("|        PROCESS-SMI V01.00 Driver Version: 01.00        |");
    out.push_back(dashLine);
    out.push_back("CPU-Util: " + std::to_string(cpuUtil) + "%");
    out.push_back("Memory Usage: " + std::to_string(memStats.usedMemoryBytes) + "B / " +
                  std::to_string(memStats.totalMemoryBytes) + "B");
    out.push_back("Memory Util: " + std::to_string(memUtil) + "%");
    out.push_back("");
    out.push_back(eqLine);
    out.push_back("Running processes and memory usage:");
    out.push_back(dashLine);

    char headerBuf[128];
    std::snprintf(headerBuf, sizeof(headerBuf), "%-16s %-18s %-18s",
                  "Process Name", "Resident Memory", "Total Memory");
    out.push_back(headerBuf);
    out.push_back(dashLine);

    // List all active (non-terminated) processes that currently occupy physical memory frames
    std::vector<std::shared_ptr<ProcessControlBlock>> processes;
    {
        std::lock_guard<std::mutex> lock(processesMutex_);
        processes = allProcesses_;
    }

    char buf[128];
    bool anyProcess = false;
    for (const auto& p : processes) {
        if (p->getState() == ProcessState::TERMINATED) continue;
        const std::size_t residentBytes = memoryManager_->getProcessMemoryUsage(p->getPID());
        if (residentBytes == 0) continue;

        const std::string residentStr = std::to_string(residentBytes) + "B";
        const std::string totalStr = std::to_string(p->getAllocatedMemory()) + "B";

        std::snprintf(buf, sizeof(buf), "%-16s %-18s %-18s",
                      p->getName().c_str(), residentStr.c_str(), totalStr.c_str());
        out.push_back(buf);
        anyProcess = true;
    }

    if (!anyProcess) {
        out.push_back("No processes currently occupying physical memory.");
    }

    out.push_back(dashLine);
    return out;
}

std::vector<std::string> Kernel::buildVmstatReport() {
    std::vector<std::string> out;
    char buf[128];

    const MemoryStatsSnapshot memStats = memoryManager_->getStats();
    const std::uint64_t idleTicks = cpu_->getIdleCpuTicks();
    const std::uint64_t activeTicks = cpu_->getActiveCpuTicks();
    const std::uint64_t totalTicks = cpu_->getTotalCpuTicks();

    std::snprintf(buf, sizeof(buf), "%12zu B total memory", memStats.totalMemoryBytes);
    out.push_back(buf);

    std::snprintf(buf, sizeof(buf), "%12zu B used memory", memStats.usedMemoryBytes);
    out.push_back(buf);

    std::snprintf(buf, sizeof(buf), "%12zu B free memory", memStats.freeMemoryBytes);
    out.push_back(buf);

    std::snprintf(buf, sizeof(buf), "%12llu idle cpu ticks", static_cast<unsigned long long>(idleTicks));
    out.push_back(buf);

    std::snprintf(buf, sizeof(buf), "%12llu active cpu ticks", static_cast<unsigned long long>(activeTicks));
    out.push_back(buf);

    std::snprintf(buf, sizeof(buf), "%12llu total cpu ticks", static_cast<unsigned long long>(totalTicks));
    out.push_back(buf);

    std::snprintf(buf, sizeof(buf), "%12llu pages paged in", static_cast<unsigned long long>(memStats.numPagedIn));
    out.push_back(buf);

    std::snprintf(buf, sizeof(buf), "%12llu pages paged out", static_cast<unsigned long long>(memStats.numPagedOut));
    out.push_back(buf);

    return out;
}

void Kernel::printWelcome() {
    consoleScreen_.print("    ____  ____  _____________   ____  _____   ____    ___  __________  ____ ");
    consoleScreen_.print("   / __ \\/ __ \\/ ____/ ___/\\ \\/ /  |/  / / / / /   /   |/_  __/ __ \\/ __ \\");
    consoleScreen_.print("  / / / / /_/ / __/  \\__ \\  \\  / /|_/ / / / / /   / /| | / / / / / / /_/ /");
    consoleScreen_.print(" / /_/ / ____/ /___ ___/ /  / / /  / / /_/ / /___/ ___ |/ / / /_/ / _, _/ ");
    consoleScreen_.print(" \\____/_/   /_____//____/  /_/_/  /_/\\____/_____/_/  |_/_/  \\____/_/ |_| ");
    consoleScreen_.print("");
    consoleScreen_.print("Welcome");
    consoleScreen_.print("CSOPESY Emulator");
    consoleScreen_.print("Agsalon - Ercia - Garcia - Ortha");
    consoleScreen_.print("");
}

void Kernel::clearScreen() {
    std::cout << "\033[2J\033[H";
}

Config Kernel::getConfig() {
    return emulatorConfig_;
}

void Kernel::scheduleProcess(std::shared_ptr<ProcessControlBlock> pcb) {
    if (scheduler_) {
        scheduler_->addProcess(pcb);
    }
}

void Kernel::spawnDummyProcess() {
    static std::mt19937_64 rng(std::random_device{}());

    // Collect valid power-of-2 sizes in [min-mem-per-proc, max-mem-per-proc] within available memory
    std::vector<std::size_t> validSizes;
    for (std::size_t sz = static_cast<std::size_t>(emulatorConfig_.getMinMemPerProc());
         sz <= static_cast<std::size_t>(emulatorConfig_.getMaxMemPerProc());
         sz <<= 1) {
        if (canAllocateProcessMemory(sz)) {
            validSizes.push_back(sz);
        }
    }
    if (validSizes.empty()) {
        return; // Cannot create a process requiring more memory than is available
    }

    std::uniform_int_distribution<std::size_t> sizeDist(0, validSizes.size() - 1);
    const std::size_t memBytes = validSizes[sizeDist(rng)];

    std::string procName = "p_" + std::to_string(nextPid_.load());
    while (processNameTaken(procName)) {
        nextPid_++;
        procName = "p_" + std::to_string(nextPid_.load());
    }

    std::shared_ptr<ProcessScreen> process = createProcess(procName, memBytes);
    if (!process) {
        return;
    }

    generateInstructions(*process);
    registerProcess(process);
    scheduleProcess(process);
}

bool Kernel::canAllocateProcessMemory(std::size_t memoryBytes) const {
    if (!isValidMemoryPowerOfTwo(memoryBytes)) {
        return false;
    }
    if (physicalMemory_ && memoryBytes > physicalMemory_->getTotalBytes()) {
        return false;
    }
    return true;
}

std::shared_ptr<ProcessScreen> Kernel::createProcess(const std::string& name, std::size_t memoryBytes) {
    if (!canAllocateProcessMemory(memoryBytes)) {
        return nullptr;
    }

    auto pcb = std::make_shared<ProcessScreen>(
        nextPid_++,
        name,
        0,
        0,
        screenWidth_,
        screenHeight_,
        memoryBytes,
        memoryManager_.get()
    );

    pcb->setOnExit([this]() {
        activeScreen_ = nullptr;
        consoleScreen_.print("Returned to main console.");
    });

    return pcb;
}

std::shared_ptr<ProcessControlBlock> Kernel::findProcessByPid(int pid) {
    std::lock_guard<std::mutex> lock(processesMutex_);
    for (const auto& pcb : allProcesses_) {
        if (pcb->getPID() == pid) {
            return pcb;
        }
    }
    return nullptr;
}
