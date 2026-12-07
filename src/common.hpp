#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#include <bcrypt.h>
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <atomic>
#include <stdexcept>
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <cstdint>
#include <mutex>
#include <thread>
#include <set>
#include <map>

namespace usb {
using u64 = uint64_t;
using u32 = uint32_t;
using u16 = uint16_t;
using u8 = uint8_t;
struct Error : std::runtime_error {
    std::wstring wide;
    explicit Error(const std::wstring& s);
};
std::wstring winerr(DWORD code = GetLastError());
std::string utf8(const std::wstring& s);
std::wstring wide(const std::string& s);
std::wstring exeDir();
std::wstring parent(const std::wstring& s);
std::wstring filename(const std::wstring& s);
std::wstring lower(std::wstring s);
std::wstring bytes(u64 n, bool ru = false);
std::wstring hex(const std::vector<u8>& s);
void require(bool ok, const std::wstring& msg);
u64 add(u64 a, u64 b);
u64 mul(u64 a, u64 b);
u16 le16(const void* p);
u32 le32(const void* p);
u64 le64(const void* p);
void put32(void* p, u32 v);
void put64(void* p, u64 v);
u32 crc(const void* p, size_t n);
struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE p) : h(p) {}
    ~Handle() {
        if (valid())
            CloseHandle(h);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& b) noexcept : h(b.h) {
        b.h = INVALID_HANDLE_VALUE;
    }
    Handle& operator=(Handle&& b) noexcept {
        if (this != &b) {
            if (valid())
                CloseHandle(h);
            h = b.h;
            b.h = INVALID_HANDLE_VALUE;
        }
        return *this;
    }
    bool valid() const {
        return h != INVALID_HANDLE_VALUE && h != nullptr;
    }
    operator HANDLE() const {
        return h;
    }
};
class File {
    Handle h_;
    u64 size_ = 0;
    bool device_ = false;

  public:
    File() = default;
    File(const std::wstring& path, bool write = false, bool create = false);
    HANDLE handle() const {
        return h_;
    }
    u64 size() const {
        return size_;
    }
    void read(u64 off, void* p, u32 n) const;
    bool tryRead(u64 off, void* p, u32 n, DWORD& err) const;
    void write(u64 off, const void* p, u32 n);
    void resize(u64 n);
    void flush();
};
class Hash {
    BCRYPT_ALG_HANDLE alg_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    std::vector<u8> object_;
    u32 length_ = 0;

  public:
    explicit Hash(const std::wstring& name = L"SHA256");
    ~Hash();
    Hash(const Hash&) = delete;
    void update(const void* p, u32 n);
    std::vector<u8> finish();
    std::vector<u8> snapshot();
};
std::vector<u8> sha256(const void* p, u32 n);
void saveText(const std::wstring& path, const std::wstring& text, bool append = false);
std::wstring readText(const std::wstring& path);
struct Range {
    u64 offset = 0, length = 0;
};
struct Partition {
    u32 number = 0;
    u64 offset = 0, length = 0;
    std::wstring fs, label, volume, letter, type;
    u64 free = 0;
    bool boot = false, efi = false;
};
struct Disk {
    u32 number = 0, logical = 512, physical = 512;
    u64 size = 0;
    std::wstring path, interfacePath, instance, model, vendor, serial, letters, table;
    bool usb = false, readOnly = false, protectedDisk = true, protectionKnown = false, ventoy = false;
    std::vector<Partition> parts;
    std::wstring identity() const;
    std::wstring caption(bool ru = false) const;
};
std::vector<Disk> disks();
Disk revalidate(const Disk& d, bool forWrite);
std::vector<u32> pathDisks(const std::wstring& path);
void rejectSameDisk(const std::wstring& file, const Disk& d);
void ensureSpace(const std::wstring& file, u64 need);
bool isAdmin();
class VolumeLocks {
    std::vector<Handle> handles_;

  public:
    VolumeLocks(const Disk& d, bool dismount);
};
struct Progress {
    u64 done = 0, total = 0, output = 0, errors = 0;
    double elapsed = 0, rate = 0;
    std::wstring stage;
    double current = 0;
};
struct Control {
    std::atomic<bool> cancel{false}, pause{false};
    std::function<void(const Progress&)> onProgress;
    ULONGLONG start = GetTickCount64(), last = 0;
    ULONGLONG stageAt = 0;
    u64 lastDone = 0, stageFirst = 0;
    std::wstring currentStage;
    u64 errors = 0;
    void checkpoint();
    void report(u64 done, u64 total, u64 output, const std::wstring& stage, bool force = false);
};
struct Options {
    u32 buffer = 4 * 1024 * 1024, retries = 2;
    int level = 3;
    bool rescue = false, gentle = false, verify = true, sleep = true;
    std::wstring hash = L"SHA256";
};
struct Result {
    u64 bytes = 0, stored = 0, bad = 0;
    std::wstring digest, message;
};
struct Reader {
    virtual ~Reader() = default;
    virtual u64 size() const = 0;
    virtual void read(u64 off, void* p, u32 n) = 0;
    virtual u32 sector() const {
        return 512;
    }
    virtual u64 badBytes() const {
        return 0;
    }
    virtual u64 storedSize() const {
        return size();
    }
    virtual std::wstring format() const {
        return L"RAW / IMG";
    }
    virtual bool compact() const {
        return false;
    }
};
class RawReader : public Reader {
    File f_;
    u64 base_, length_;
    u32 sector_;

  public:
    explicit RawReader(const std::wstring& path, u64 base = 0, u64 length = 0, u32 sector = 512);
    u64 size() const override {
        return length_;
    }
    u32 sector() const override {
        return sector_;
    }
    void read(u64 off, void* p, u32 n) override;
};
struct ImageInfo {
    std::wstring format, table;
    u64 logical = 0, stored = 0, bad = 0;
    u32 sector = 512;
    std::vector<Partition> parts;
};
std::unique_ptr<Reader> openImage(const std::wstring& path, Control* ctl = nullptr);
ImageInfo inspect(Reader& r);
std::wstring describe(const ImageInfo& info, bool ru = false);
std::vector<Range> compactRanges(Reader& r, const ImageInfo& info, std::wstring& notes);
Result backup(Reader& source, const std::wstring& output, const Options& options, Control& ctl,
              bool compact = false, bool resume = false, const std::wstring& identity = L"");
Result restore(Reader& source, File& target, u64 base, u64 capacity, const Options& options, Control& ctl,
               bool adjustGpt = false);
Result verifyImage(const std::wstring& path, const Options& options, Control& ctl);
Result compare(Reader& a, Reader& b, const Options& options, Control& ctl);
void createIso(const std::vector<std::wstring>& paths, const std::wstring& output, const std::wstring& label,
               int systems, const std::wstring& boot, Control& ctl);
struct Entry {
    std::wstring name;
    u64 size = 0, id = 0;
    bool directory = false;
};
class Browser {
  public:
    virtual ~Browser() = default;
    virtual std::vector<Entry> list(u64 dir) = 0;
    virtual void extract(const Entry& entry, const std::wstring& dest, Control& ctl) = 0;
    virtual u64 root() const = 0;
};
std::unique_ptr<Browser> browse(Reader& r, const Partition& p);
int cli(const std::vector<std::wstring>& args);
} // namespace usb
