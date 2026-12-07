// wiikit runtime — a GameCube memory card in slot A (EXI channel 0, device 0).
//
// The card is a serial flash chip; the SDK's CARD library talks to it with a
// handful of commands (ID, status, read array, page program, sector erase)
// and keeps its own file system on it (header, two directories, two block
// maps, then 8 KiB data blocks). The host file is that flash, byte for byte:
// the same "raw" image Dolphin reads and writes (MemoryCardA.USA.raw...).
#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

class MemCard {
public:
    using Clock = std::chrono::steady_clock;

    // Opens the image at `path`, creating and formatting a 251-block card if
    // there is none. Throws std::runtime_error when the file is unusable.
    MemCard(const std::string& path, bool japanese);
    ~MemCard();

    // The 12-byte flash ID the console's SRAM remembers for this card: the
    // CARD library accepts a card as this console's only when they agree.
    std::array<uint8_t, 12> sram_flash_id() const;

    void select(bool on);                  // chip select: commands begin and end here
    uint8_t byte(uint8_t in);              // one byte each way
    bool interrupt();                      // an erase or program finished (if enabled)
    Clock::time_point next_event() const;  // when a busy operation ends

private:
    std::string path_;
    std::FILE* file_ = nullptr;
    std::vector<uint8_t> flash_;
    std::vector<uint8_t> page_;            // bytes of a page program
    uint32_t addr_ = 0, pos_ = 0;
    uint8_t cmd_ = 0;
    uint8_t status_ = 0x41;                // ready, and unlocked: the SDK skips its DSP unlock
    bool irq_on_ = false, irq_ = false, busy_ = false;
    Clock::time_point done_at_{};

    void persist(uint32_t at, uint32_t len);
    void start_busy(std::chrono::microseconds t);
    void poll();
};
