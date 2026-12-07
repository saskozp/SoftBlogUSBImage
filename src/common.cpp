#include "common.hpp"
#include <shlobj.h>
#include <cstdio>

namespace usb {
std::string utf8(const std::wstring& s) {
    if (s.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n, nullptr, nullptr);
    return r;
}
std::wstring wide(const std::string& s) {
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    require(n > 0, L"Invalid UTF-8");
    std::wstring r(n, 0);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), r.data(), n);
    return r;
}
Error::Error(const std::wstring& s) : std::runtime_error(utf8(s)), wide(s) {}
std::wstring winerr(DWORD code) {
    wchar_t* p = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, (wchar_t*)&p, 0, nullptr);
    std::wstring s = p ? p : L"Windows error";
    if (p)
        LocalFree(p);
    while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n'))
        s.pop_back();
    return s + L" (" + std::to_wstring(code) + L")";
}
void require(bool ok, const std::wstring& msg) {
    if (!ok)
        throw Error(msg);
}
u64 add(u64 a, u64 b) {
    require(a <= UINT64_MAX - b, L"Integer overflow");
    return a + b;
}
u64 mul(u64 a, u64 b) {
    require(!b || a <= UINT64_MAX / b, L"Integer overflow");
    return a * b;
}
u16 le16(const void* p) {
    auto q = (const u8*)p;
    return u16(q[0] | u16(q[1]) << 8);
}
u32 le32(const void* p) {
    auto q = (const u8*)p;
    return u32(q[0]) | u32(q[1]) << 8 | u32(q[2]) << 16 | u32(q[3]) << 24;
}
u64 le64(const void* p) {
    return le32(p) | (u64(le32((const u8*)p + 4)) << 32);
}
void put32(void* p, u32 v) {
    auto q = (u8*)p;
    for (int i = 0; i < 4; i++)
        q[i] = u8(v >> (i * 8));
}
void put64(void* p, u64 v) {
    put32(p, u32(v));
    put32((u8*)p + 4, u32(v >> 32));
}
u32 crc(const void* p, size_t n) {
    u32 c = ~0u;
    auto q = (const u8*)p;
    for (size_t i = 0; i < n; i++) {
        c ^= q[i];
        for (int j = 0; j < 8; j++)
            c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
    }
    return ~c;
}
std::wstring exeDir() {
    wchar_t b[32768];
    DWORD n = GetModuleFileNameW(nullptr, b, 32768);
    return parent(std::wstring(b, n));
}
std::wstring parent(const std::wstring& s) {
    auto n = s.find_last_of(L"\\/");
    return n == s.npos ? L"." : s.substr(0, n + 1);
}
std::wstring filename(const std::wstring& s) {
    auto n = s.find_last_of(L"\\/");
    return n == s.npos ? s : s.substr(n + 1);
}
std::wstring lower(std::wstring s) {
    if (!s.empty())
        CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}
std::wstring bytes(u64 n, bool ru) {
    const wchar_t* en[] = {L"B", L"KB", L"MB", L"GB", L"TB", L"PB"};
    const wchar_t* rs[] = {L"Б", L"КБ", L"МБ", L"ГБ", L"ТБ", L"ПБ"};
    double v = (double)n;
    int i = 0;
    while (v >= 1024 && i < 5) {
        v /= 1024;
        i++;
    }
    std::wostringstream o;
    o << std::fixed << std::setprecision(i ? 2 : 0) << v << L" " << (ru ? rs[i] : en[i]);
    return o.str();
}
std::wstring hex(const std::vector<u8>& s) {
    const wchar_t* t = L"0123456789abcdef";
    std::wstring r;
    for (auto b : s) {
        r += t[b >> 4];
        r += t[b & 15];
    }
    return r;
}
File::File(const std::wstring& path, bool write, bool create) {
    device_ = path.rfind(L"\\\\.\\", 0) == 0 || path.rfind(L"\\\\?\\Volume{", 0) == 0 ||
              lower(path).find(L"#{53f56307-b6bf-11d0-94f2-00a0c91efb8b}") != std::wstring::npos;
    DWORD access = GENERIC_READ | (write ? GENERIC_WRITE : 0);
    h_ = Handle(CreateFileW(path.c_str(), access,
                            device_ ? FILE_SHARE_READ | FILE_SHARE_WRITE : FILE_SHARE_READ, nullptr,
                            create ? CREATE_NEW : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    require(h_.valid(), L"Open: " + path + L"\r\n" + winerr());
    require(GetFileType(h_) == FILE_TYPE_DISK, L"Only regular files and disk devices are supported");
    LARGE_INTEGER n{};
    if (device_) {
        GET_LENGTH_INFORMATION l{};
        DWORD out = 0;
        require(DeviceIoControl(h_, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &l, sizeof(l), &out, nullptr) !=
                    0,
                L"Device length: " + winerr());
        size_ = l.Length.QuadPart;
    } else {
        require(GetFileSizeEx(h_, &n) != 0, L"File size: " + winerr());
        size_ = n.QuadPart;
    }
}
bool File::tryRead(u64 off, void* p, u32 n, DWORD& err) const {
    if (off > size_ || n > size_ - off) {
        err = ERROR_HANDLE_EOF;
        return false;
    }
    LARGE_INTEGER pos{};
    pos.QuadPart = off;
    if (!SetFilePointerEx(h_, pos, nullptr, FILE_BEGIN)) {
        err = GetLastError();
        return false;
    }
    DWORD got = 0;
    if (!ReadFile(h_, p, n, &got, nullptr)) {
        err = GetLastError();
        return false;
    }
    if (got != n) {
        err = ERROR_HANDLE_EOF;
        return false;
    }
    err = 0;
    return true;
}
void File::read(u64 off, void* p, u32 n) const {
    DWORD e = 0;
    require(tryRead(off, p, n, e), L"Read @ " + std::to_wstring(off) + L": " + winerr(e));
}
void File::write(u64 off, const void* p, u32 n) {
    if (device_)
        require(off <= size_ && n <= size_ - off, L"Write exceeds device boundary");
    LARGE_INTEGER pos{};
    pos.QuadPart = off;
    require(SetFilePointerEx(h_, pos, nullptr, FILE_BEGIN) != 0, L"Seek: " + winerr());
    DWORD got = 0;
    require(WriteFile(h_, p, n, &got, nullptr) && got == n,
            L"Write @ " + std::to_wstring(off) + L": " + winerr());
    size_ = std::max(size_, add(off, n));
}
void File::resize(u64 n) {
    require(!device_, L"Cannot resize physical device");
    LARGE_INTEGER p{};
    p.QuadPart = n;
    require(SetFilePointerEx(h_, p, nullptr, FILE_BEGIN) && SetEndOfFile(h_), L"Resize: " + winerr());
    size_ = n;
}
void File::flush() {
    require(FlushFileBuffers(h_) != 0, L"Flush: " + winerr());
}
Hash::Hash(const std::wstring& name) {
    require(name == L"SHA256" || name == L"SHA512" || name == L"SHA1" || name == L"MD5", L"Unknown hash");
    require(BCryptOpenAlgorithmProvider(&alg_, name.c_str(), nullptr, 0) >= 0, L"Hash provider");
    DWORD n = 0, length = 0;
    BCryptGetProperty(alg_, BCRYPT_OBJECT_LENGTH, (PUCHAR)&length, sizeof(length), &n, 0);
    object_.resize(length);
    BCryptGetProperty(alg_, BCRYPT_HASH_LENGTH, (PUCHAR)&length_, sizeof(length_), &n, 0);
    if (BCryptCreateHash(alg_, &hash_, object_.data(), (ULONG)object_.size(), nullptr, 0, 0) < 0) {
        BCryptCloseAlgorithmProvider(alg_, 0);
        alg_ = nullptr;
        throw Error(L"Hash initialization failed");
    }
}
Hash::~Hash() {
    if (hash_)
        BCryptDestroyHash(hash_);
    if (alg_)
        BCryptCloseAlgorithmProvider(alg_, 0);
}
void Hash::update(const void* p, u32 n) {
    require(BCryptHashData(hash_, (PUCHAR)p, n, 0) >= 0, L"Hash update failed");
}
std::vector<u8> Hash::finish() {
    std::vector<u8> b(length_);
    require(BCryptFinishHash(hash_, b.data(), length_, 0) >= 0, L"Hash finalization failed");
    return b;
}
std::vector<u8> Hash::snapshot() {
    std::vector<u8> obj(object_.size()), out(length_);
    BCRYPT_HASH_HANDLE copy = nullptr;
    require(BCryptDuplicateHash(hash_, &copy, obj.data(), (ULONG)obj.size(), 0) >= 0,
            L"Hash snapshot failed");
    auto s = BCryptFinishHash(copy, out.data(), (ULONG)out.size(), 0);
    BCryptDestroyHash(copy);
    require(s >= 0, L"Hash snapshot failed");
    return out;
}
std::vector<u8> sha256(const void* p, u32 n) {
    Hash h;
    h.update(p, n);
    return h.finish();
}
void saveText(const std::wstring& path, const std::wstring& text, bool append) {
    Handle h(CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                         append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    require(h.valid(), L"Save text: " + path + L" " + winerr());
    if (append) {
        LARGE_INTEGER z{};
        SetFilePointerEx(h, z, nullptr, FILE_END);
    }
    auto s = utf8(text);
    DWORD n = 0;
    require(WriteFile(h, s.data(), (DWORD)s.size(), &n, nullptr) && n == s.size(), L"Save text failed");
}
std::wstring readText(const std::wstring& path) {
    File f(path);
    require(f.size() < 16 * 1024 * 1024, L"Text file too large");
    std::string s((size_t)f.size(), 0);
    f.read(0, s.data(), (u32)s.size());
    if (s.rfind("\xef\xbb\xbf", 0) == 0)
        s.erase(0, 3);
    return wide(s);
}
void Control::checkpoint() {
    if (cancel)
        throw Error(L"CANCELLED");
    while (pause) {
        if (cancel)
            throw Error(L"CANCELLED");
        Sleep(80);
    }
}
void Control::report(u64 done, u64 total, u64 output, const std::wstring& stage, bool force) {
    checkpoint();
    auto now = GetTickCount64();
    bool changed = stage != currentStage;
    if (changed) {
        currentStage = stage;
        stageAt = now;
        stageFirst = lastDone = done;
    }
    if (!force && !changed && now - last < 150)
        return;
    double elapsed = (now - start) / 1000., phase = (now - stageAt) / 1000.,
           current =
               !changed && now > last && done >= lastDone ? (done - lastDone) * 1000. / (now - last) : 0;
    last = now;
    lastDone = done;
    if (onProgress)
        onProgress({done, total, output, errors, elapsed,
                    phase > 0 && done >= stageFirst ? (done - stageFirst) / phase : 0, stage, current});
}
RawReader::RawReader(const std::wstring& path, u64 base, u64 length, u32 sector)
    : f_(path), base_(base), length_(length ? length : f_.size()), sector_(sector) {
    require(base <= f_.size() && length_ <= f_.size() - base, L"Invalid source range");
}
void RawReader::read(u64 off, void* p, u32 n) {
    require(off <= length_ && n <= length_ - off, L"Read exceeds source range");
    if (!n)
        return;
    u64 pos = add(base_, off);
    if (pos % sector_ || n % sector_) {
        u64 start = pos / sector_ * sector_, end = (pos + n + sector_ - 1) / sector_ * sector_;
        if (end <= f_.size()) {
            std::vector<u8> b((size_t)(end - start));
            f_.read(start, b.data(), (u32)b.size());
            memcpy(p, b.data() + pos - start, n);
            return;
        }
    }
    f_.read(pos, p, n);
}
bool isAdmin() {
    BOOL yes = FALSE;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID sid = nullptr;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0,
                                 0, &sid)) {
        CheckTokenMembership(nullptr, sid, &yes);
        FreeSid(sid);
    }
    return yes != FALSE;
}
} // namespace usb
