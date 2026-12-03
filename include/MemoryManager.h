#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include "PhysicalMemory.h"

enum class PageReplacementPolicy {
    FIFO,
    LRU
};

struct PageTableEntry {
    bool valid = false;
    int frameIndex = -1;
    bool inBackingStore = false;
    std::size_t backingStoreLine = 0; // 1-based data line index (line 0 is the header)
    bool dirty = false;

    std::size_t physicalBaseAddress(std::size_t frameSize) const {
        return frameIndex >= 0 ? static_cast<std::size_t>(frameIndex) * frameSize : 0;
    }
};

struct MemoryStatsSnapshot {
    std::size_t totalMemoryBytes = 0;
    std::size_t usedMemoryBytes = 0;
    std::size_t freeMemoryBytes = 0;
    std::size_t frameSizeBytes = 0;
    std::size_t totalFrames = 0;
    std::size_t usedFrames = 0;
    std::size_t freeFrames = 0;
    std::uint64_t numPagedIn = 0;
    std::uint64_t numPagedOut = 0;
};

class MemoryManager {
public:
    static constexpr const char* DEFAULT_BACKING_STORE_PATH = "csopesy-backing-store.txt";

    using EvictionNotifier = std::function<void(int victimPid, std::size_t victimVirtualPage, std::size_t backingStoreLine)>;

    MemoryManager(PhysicalMemory& physicalMemory,
                  const std::string& backingStorePath = DEFAULT_BACKING_STORE_PATH,
                  PageReplacementPolicy policy = PageReplacementPolicy::FIFO);
    ~MemoryManager();

    PhysicalMemory& getPhysicalMemory() { return physicalMemory_; }
    const PhysicalMemory& getPhysicalMemory() const { return physicalMemory_; }

    std::size_t computeRequiredPages(std::size_t processMemoryBytes) const;

    void setEvictionNotifier(EvictionNotifier notifier);

    int ensurePageResident(int pid,
                           std::size_t virtualPage,
                           PageTableEntry& entry,
                           bool isWrite = false,
                           bool pinFrame = false);

    void unpinPage(const PageTableEntry& entry);

    std::uint8_t readVirtualByte(int pid,
                                 std::size_t virtualAddress,
                                 std::vector<PageTableEntry>& pageTable);

    void writeVirtualByte(int pid,
                          std::size_t virtualAddress,
                          std::uint8_t value,
                          std::vector<PageTableEntry>& pageTable);

    std::uint16_t readVirtualUint16(int pid,
                                    std::size_t virtualAddress,
                                    std::vector<PageTableEntry>& pageTable);

    void writeVirtualUint16(int pid,
                            std::size_t virtualAddress,
                            std::uint16_t value,
                            std::vector<PageTableEntry>& pageTable);

    void releaseProcessMemory(int pid, std::vector<PageTableEntry>& pageTable);

    std::size_t writePageToBackingStore(int pid,
                                        std::size_t virtualPage,
                                        const std::vector<std::uint8_t>& pageBytes,
                                        std::size_t existingLine = 0);

    std::vector<std::uint8_t> readPageFromBackingStore(std::size_t lineIndex) const;

    MemoryStatsSnapshot getStats() const;
    std::uint64_t getNumPagedIn() const;
    std::uint64_t getNumPagedOut() const;
    std::size_t getProcessMemoryUsage(int pid) const;

private:
    struct BackingSlot {
        bool inUse = false;
        int pid = -1;
        std::size_t virtualPage = 0;
        std::string hexLine;
    };

    int selectVictimFrameLocked() const;
    void initializeBackingStoreFile();
    void flushBackingStoreFileLocked();
    std::vector<std::uint8_t> readPageFromBackingStoreLocked(std::size_t lineIndex) const;

    static std::string resolveBackingStorePath(const std::string& requestedPath);
    static std::string bytesToHexLine(const std::vector<std::uint8_t>& bytes);
    static std::vector<std::uint8_t> hexLineToBytes(const std::string& line, std::size_t expectedBytes);

    PhysicalMemory& physicalMemory_;
    std::string backingStorePath_;
    PageReplacementPolicy policy_;
    EvictionNotifier evictionNotifier_;

    mutable std::mutex memoryMutex_;
    mutable std::fstream backingFile_;
    std::atomic<std::uint64_t> accessCounter_{0};
    std::atomic<std::uint64_t> numPagedIn_{0};
    std::atomic<std::uint64_t> numPagedOut_{0};

    std::vector<BackingSlot> backingSlots_;
};
