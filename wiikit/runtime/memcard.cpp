// wiikit runtime — a GameCube memory card in slot A. See memcard.h.
#include "rt.h"
#include "memcard.h"
#include "achieve.h"
#include <chrono>
#include <algorithm>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <random>
#include <stdexcept>

namespace {

constexpr uint32_t BLOCK = 0x2000;          // the CARD library's block, the flash's erase sector
constexpr uint32_t MBIT = 0x20000;
constexpr uint16_t SIZE_MBIT = 16;          // 16 Mbit: 2 MiB, 251 blocks for files

enum : uint8_t {
    CMD_ID = 0x00, CMD_READ = 0x52, CMD_IRQ = 0x81, CMD_STATUS = 0x83, CMD_VENDOR = 0x85,
    CMD_CLEAR = 0x89, CMD_ERASE = 0xF1, CMD_PROGRAM = 0xF2, CMD_ERASE_ALL = 0xF4,
};
enum : uint8_t { ST_READY = 0x01, ST_PROGRAM_ERR = 0x08, ST_ERASE_ERR = 0x10, ST_BUSY = 0x80 };

void be16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }

// The CARD library's checksum: the sum and the sum of complements of the
// big-endian halfwords, 0xFFFF written as 0.
void card_checksum(const uint8_t* p, uint32_t len, uint8_t* out) {
    uint16_t sum = 0, inv = 0;
    for (uint32_t i = 0; i + 1 < len; i += 2) {
        uint16_t w = uint16_t(p[i] << 8 | p[i + 1]);
        sum = uint16_t(sum + w);
        inv = uint16_t(inv + uint16_t(~w));
    }
    be16(out, sum == 0xFFFF ? 0 : sum);
    be16(out + 2, inv == 0xFFFF ? 0 : inv);
}

// The SDK's pseudo-random step, used by CARDFormat to mix the console's flash
// ID into the card's serial with the format time as the seed.
uint64_t lcg(uint64_t x) { return (x * 1103515245u + 12345u) >> 16; }

// A card as CARDFormat leaves it: the header (serial, format time, size,
// encoding), two empty directories and two block maps with every file block
// free. Everything else is erased flash (0xFF).
std::vector<uint8_t> blank_card(bool japanese) {
    std::vector<uint8_t> f(SIZE_MBIT * MBIT, 0xFF);
    uint8_t* h = f.data();
    std::random_device rd;
    for (int i = 0; i < 12; ++i) h[i] = uint8_t(rd());
    // the format time in the console's time base (40.5 MHz) since 2000
    uint64_t ticks = uint64_t(std::time(nullptr) - 946684800) * 40500000ull;
    for (int i = 0; i < 8; ++i) h[12 + i] = uint8_t(ticks >> (56 - 8 * i));
    std::memset(h + 0x14, 0, 0x12);         // SRAM bias, language, VI flag, slot 0
    be16(h + 0x22, SIZE_MBIT);
    be16(h + 0x24, japanese ? 1 : 0);       // character encoding: ANSI or Shift-JIS
    card_checksum(h, 0x1FC, h + 0x1FC);
    for (int b = 1; b <= 2; ++b) {          // directories: 127 empty entries
        uint8_t* d = h + b * BLOCK;
        be16(d + 0x1FFA, 0);                // update counter
        card_checksum(d, 0x1FFC, d + 0x1FFC);
    }
    for (int b = 3; b <= 4; ++b) {          // block maps
        uint8_t* m = h + b * BLOCK;
        std::memset(m, 0, BLOCK);
        be16(m + 4, 0);                                     // update counter
        be16(m + 6, uint16_t(f.size() / BLOCK - 5));        // free blocks
        be16(m + 8, 4);                                     // last block allocated
        card_checksum(m + 4, BLOCK - 4, m);
    }
    return f;
}

}  // namespace

MemCard::MemCard(const std::string& path, bool japanese) : path_(path) {
    namespace fs = std::filesystem;
    fs::path p = fs::u8path(path);
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    if (!fs::exists(p)) {
        // written beside, then renamed: a crash never leaves half a card
        auto fresh = blank_card(japanese);
        fs::path tmp = p;
        tmp += ".new";
        std::FILE* t = std::fopen(tmp.string().c_str(), "wb");
        if (!t || std::fwrite(fresh.data(), 1, fresh.size(), t) != fresh.size() || std::fclose(t) != 0)
            throw std::runtime_error("cannot create the memory card " + std::string(rt_file(tmp.string().c_str())));
        fs::rename(tmp, p);
    }
    auto size = fs::file_size(p);
    if (size < 4 * MBIT || size > 128 * MBIT || (size & (size - 1)))
        throw std::runtime_error(std::string(rt_file(path.c_str())) + ": not a raw GameCube memory card (" + std::to_string(size) + " bytes)");
    file_ = std::fopen(p.string().c_str(), "r+b");
    if (!file_) throw std::runtime_error("cannot open the memory card " + std::string(rt_file(path.c_str())));
    flash_.resize(size);
    if (std::fread(flash_.data(), 1, size, file_) != size) throw std::runtime_error("cannot read " + std::string(rt_file(path.c_str())));
}

MemCard::~MemCard() {
    if (file_) std::fclose(file_);
}

std::array<uint8_t, 12> MemCard::sram_flash_id() const {
    // CARDFormat wrote serial[i] = flash_id[i] + rand_i, the generator seeded
    // with the format time: take the random part back out.
    uint64_t seed = 0;
    for (int i = 12; i < 20; ++i) seed = seed << 8 | flash_[i];
    std::array<uint8_t, 12> id{};
    for (int i = 0; i < 12; ++i) {
        seed = lcg(seed);
        id[i] = uint8_t(flash_[i] - uint8_t(seed));
        seed = lcg(seed) & 0x7FFF;
    }
    return id;
}

void MemCard::persist(uint32_t at, uint32_t len) {
    bool ok = std::fseek(file_, long(at), SEEK_SET) == 0 &&
              std::fwrite(flash_.data() + at, 1, len, file_) == len && std::fflush(file_) == 0;
    if (!ok) {
        std::fprintf(stderr, "card: cannot write %u bytes at 0x%X to %s\n", len, at, rt_file(path_.c_str()));
        status_ |= cmd_ == CMD_PROGRAM ? ST_PROGRAM_ERR : ST_ERASE_ERR;
    }
}

void MemCard::start_busy(std::chrono::microseconds t) {
    busy_ = true;
    status_ = uint8_t((status_ & ~ST_READY) | ST_BUSY);
    done_at_ = Clock::now() + t;
}

void MemCard::poll() {
    if (busy_ && Clock::now() >= done_at_) {
        busy_ = false;
        status_ = uint8_t((status_ & ~ST_BUSY) | ST_READY);
        irq_ = true;
    }
}

bool MemCard::interrupt() {
    poll();
    return irq_on_ && irq_;
}

MemCard::Clock::time_point MemCard::next_event() const {
    return busy_ ? done_at_ : Clock::now() + std::chrono::milliseconds(100);
}

void MemCard::select(bool on) {
    if (on) {
        pos_ = 0;
        page_.clear();
        return;
    }
    // deselect ends a command: erase and program take effect here
    static const bool dbg = std::getenv("WIIKIT_CARDDBG") != nullptr;
    if (dbg && cmd_ != 0xFF && cmd_ != CMD_STATUS && cmd_ != CMD_ID) std::fprintf(stderr, "card: cmd %02X addr %06X len %u%s\n", cmd_, addr_, pos_, cmd_ == CMD_PROGRAM ? " PROGRAM" : cmd_ == CMD_ERASE ? " ERASE" : "");
    uint32_t mask = uint32_t(flash_.size() - 1);
    if (cmd_ == CMD_ERASE && pos_ >= 3) {
        uint32_t at = addr_ & mask & ~(BLOCK - 1);
        std::fill_n(flash_.begin() + at, BLOCK, uint8_t(0xFF));
        persist(at, BLOCK);
        start_busy(std::chrono::microseconds(500));
    } else if (cmd_ == CMD_ERASE_ALL && pos_ >= 3) {
        std::fill(flash_.begin(), flash_.end(), uint8_t(0xFF));
        persist(0, uint32_t(flash_.size()));
        start_busy(std::chrono::milliseconds(5));
    } else if (cmd_ == CMD_PROGRAM && !page_.empty()) {
        // a page is 128 bytes: the address wraps inside it
        uint32_t base = addr_ & mask & ~0x7Fu;
        for (size_t i = 0; i < page_.size(); ++i) {
            uint32_t a = base | ((addr_ + uint32_t(i)) & 0x7F);
            flash_[a] = page_[i];
        }
        persist(base, 0x80);
        start_busy(std::chrono::microseconds(100));
    }
    cmd_ = 0xFF;
}

uint8_t MemCard::byte(uint8_t in) {
    uint32_t i = pos_++;
    if (i == 0) {
        cmd_ = in;
        addr_ = 0;
        if (cmd_ == CMD_CLEAR) {
            poll();
            status_ &= uint8_t(~(ST_PROGRAM_ERR | ST_ERASE_ERR));
            irq_ = false;
        }
        return 0xFF;
    }
    switch (cmd_) {
    case CMD_ID:                            // 0x00 0x00, then the 32-bit ID: the size in Mbit
        if (i >= 2 && i <= 5) return i == 5 ? uint8_t(flash_.size() / MBIT) : 0;
        return 0;
    case CMD_STATUS:
        poll();
        return status_;
    case CMD_VENDOR:                        // a Macronix part
        return (i & 1) ? 0xC2 : 0x22;
    case CMD_IRQ:
        if (i == 1) irq_on_ = in != 0;
        return 0xFF;
    case CMD_READ:
    case CMD_ERASE:
    case CMD_ERASE_ALL:
    case CMD_PROGRAM:
        // the address: 7 bits of sector, 8 of 512-byte page, then 2 and 7 bits
        if (i == 1) { addr_ = uint32_t(in & 0x7F) << 17; return 0xFF; }
        if (i == 2) { addr_ |= uint32_t(in) << 9; return 0xFF; }
        if (i == 3) { addr_ |= uint32_t(in & 3) << 7; return 0xFF; }
        if (i == 4) {
            addr_ |= in & 0x7F;
            if (cmd_ == CMD_READ && addr_ >= 0xA000) {   // file data (not the directory): a save is being loaded; one message per burst of reads
                static auto last = std::chrono::steady_clock::time_point{};
                auto now = std::chrono::steady_clock::now();
                if (now - last > std::chrono::seconds(5)) achieve_save_loaded();
                last = now;
            }
            return 0xFF;
        }
        if (cmd_ == CMD_PROGRAM) {
            if (page_.size() < 0x80) page_.push_back(in);
            return 0xFF;
        }
        if (cmd_ == CMD_READ && i >= 9) {   // four dummy bytes, then the data
            uint32_t mask = uint32_t(flash_.size() - 1);
            return flash_[(addr_ + (i - 9)) & mask];
        }
        return 0xFF;
    default:
        return 0xFF;
    }
}
