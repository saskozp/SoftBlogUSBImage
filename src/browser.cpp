#include "common.hpp"
#include <cstring>

namespace usb {
static std::wstring safeName(std::wstring s) {
    require(!s.empty() && s != L"." && s != L"..", L"Invalid image filename");
    for (wchar_t c : s)
        require(c >= 32 && wcschr(L"/\\:*?\"<>|", c) == nullptr, L"Unsafe image filename");
    require(s.back() != L'.' && s.back() != L' ', L"Unsafe trailing filename character");
    auto base = lower(s.substr(0, s.find(L'.')));
    require(base != L"con" && base != L"prn" && base != L"aux" && base != L"nul" &&
                !(base.size() == 4 && (base.rfind(L"com", 0) == 0 || base.rfind(L"lpt", 0) == 0) &&
                  base[3] >= L'1' && base[3] <= L'9'),
            L"Reserved Windows filename");
    return s;
}
class FatBrowser : public Browser {
    Reader& r_;
    Partition p_;
    bool f32_;
    u32 sec_, cluster_, rootEntries_, rootCluster_;
    u64 rootAt_, data_, count_;
    std::vector<u8> fat_;
    u32 next(u32 c) {
        require(c >= 2 && c < count_ + 2, L"FAT cluster outside volume");
        return f32_ ? le32(fat_.data() + (size_t)c * 4) & 0x0fffffff : le16(fat_.data() + (size_t)c * 2);
    }
    u64 at(u32 c) {
        require(c >= 2 && c < count_ + 2, L"FAT cluster outside volume");
        return p_.offset + data_ + mul(c - 2, cluster_);
    }
    std::vector<u8> dir(u64 id) {
        if (!f32_ && id == 0) {
            std::vector<u8> b(rootEntries_ * 32);
            r_.read(rootAt_, b.data(), (u32)b.size());
            return b;
        }
        std::vector<u8> b;
        u32 c = (u32)id;
        std::set<u32> seen;
        for (;;) {
            require(seen.insert(c).second, L"Cyclic FAT directory chain");
            require(b.size() + cluster_ <= 64 * 1024 * 1024, L"FAT directory too large");
            size_t old = b.size();
            b.resize(old + cluster_);
            r_.read(at(c), b.data() + old, cluster_);
            c = next(c);
            if (c >= (f32_ ? 0x0ffffff8u : 0xfff8u))
                break;
            require(c >= 2 && c < count_ + 2, L"Invalid FAT directory chain");
        }
        return b;
    }

  public:
    FatBrowser(Reader& r, const Partition& p) : r_(r), p_(p) {
        std::vector<u8> b(512);
        r.read(p.offset, b.data(), 512);
        f32_ = p.fs == L"FAT32";
        sec_ = le16(b.data() + 11);
        u32 spc = b[13], reserved = le16(b.data() + 14), fats = b[16], fat = le16(b.data() + 22);
        rootEntries_ = le16(b.data() + 17);
        rootCluster_ = f32_ ? le32(b.data() + 44) : 0;
        if (!fat)
            fat = le32(b.data() + 36);
        u64 sectors = le16(b.data() + 19);
        if (!sectors)
            sectors = le32(b.data() + 32);
        require(sec_ >= 512 && sec_ <= 4096 && !(sec_ & (sec_ - 1)) && spc && !(spc & (spc - 1)) &&
                    fats >= 1 && fats <= 2 && reserved && fat,
                L"Invalid FAT geometry");
        cluster_ = sec_ * spc;
        u64 rootSectors = (rootEntries_ * 32 + sec_ - 1) / sec_;
        data_ = (reserved + mul(fats, fat) + rootSectors) * sec_;
        require(sectors > data_ / sec_ && mul(sectors, sec_) <= p.length, L"FAT browser bounds");
        count_ = (sectors - data_ / sec_) / spc;
        u64 fatBytes = mul(fat, sec_);
        require(fatBytes <= 256 * 1024 * 1024 && mul(count_ + 2, f32_ ? 4 : 2) <= fatBytes,
                L"FAT table bounds");
        u32 active = f32_ && (le16(b.data() + 40) & 0x80) ? le16(b.data() + 40) & 15 : 0;
        require(active < fats, L"Invalid active FAT");
        fat_.resize((size_t)fatBytes);
        r.read(p.offset + (reserved + mul(active, fat)) * sec_, fat_.data(), (u32)fatBytes);
        rootAt_ = p.offset + (reserved + mul(fats, fat)) * sec_;
    }
    u64 root() const override {
        return f32_ ? rootCluster_ : 0;
    }
    std::vector<Entry> list(u64 id) override {
        auto b = dir(id);
        std::vector<Entry> out;
        std::wstring lfn;
        int expected = 0;
        u8 checksum = 0;
        bool valid = false;
        for (size_t at = 0; at + 32 <= b.size(); at += 32) {
            auto p = b.data() + at;
            if (!p[0])
                break;
            if (p[0] == 0xe5) {
                lfn.clear();
                valid = false;
                continue;
            }
            if (p[11] == 0x0f) {
                int order = p[0] & 31;
                if (p[0] & 0x40) {
                    require(order > 0 && order <= 20, L"Invalid FAT long filename length");
                    lfn.assign(order * 13, 0);
                    expected = order;
                    checksum = p[13];
                    valid = true;
                }
                if (!valid || order != expected || p[13] != checksum || p[12] != 0 || le16(p + 26) != 0) {
                    valid = false;
                    continue;
                }
                int pos[] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
                for (int j = 0; j < 13; j++) {
                    u16 c = le16(p + pos[j]);
                    lfn[(order - 1) * 13 + j] = c == 0xffff ? 0 : wchar_t(c);
                }
                expected--;
                continue;
            }
            if (p[11] & 8) {
                valid = false;
                lfn.clear();
                continue;
            }
            u8 sum = 0;
            for (int i = 0; i < 11; i++)
                sum = u8(((sum & 1) ? 0x80 : 0) + (sum >> 1) + p[i]);
            std::wstring name;
            if (valid && expected == 0 && sum == checksum) {
                name = lfn;
                auto end = name.find(L'\0');
                if (end != name.npos)
                    name.resize(end);
            } else {
                char shortn[13]{};
                int n = 0;
                for (int i = 0; i < 8 && p[i] != ' '; i++)
                    shortn[n++] = (char)p[i];
                if (p[8] != ' ') {
                    shortn[n++] = '.';
                    for (int i = 8; i < 11 && p[i] != ' '; i++)
                        shortn[n++] = (char)p[i];
                }
                wchar_t w[32];
                int count = MultiByteToWideChar(CP_OEMCP, 0, shortn, n, w, 32);
                name.assign(w, count);
            }
            valid = false;
            lfn.clear();
            if (name == L"." || name == L"..")
                continue;
            safeName(name);
            Entry e;
            e.name = name;
            e.directory = (p[11] & 16) != 0;
            e.id = le16(p + 26) | (f32_ ? u64(le16(p + 20)) << 16 : 0);
            e.size = le32(p + 28);
            out.push_back(e);
            require(out.size() < 1000000, L"Directory entry limit");
        }
        return out;
    }
    void extract(const Entry& e, const std::wstring& dest, Control& ctl) override {
        require(!e.directory, L"Navigate into a folder, then select a file");
        safeName(e.name);
        ensureSpace(dest, e.size);
        require(GetFileAttributesW(dest.c_str()) == INVALID_FILE_ATTRIBUTES, L"Destination already exists");
        std::wstring partial = dest + L".partial";
        {
            File out(partial, true, true);
            std::vector<u8> b(cluster_);
            u64 done = 0;
            u32 cl = (u32)e.id;
            std::set<u32> seen;
            while (done < e.size) {
                ctl.checkpoint();
                require(seen.insert(cl).second, L"Cyclic FAT file chain");
                u32 n = (u32)std::min<u64>(cluster_, e.size - done);
                r_.read(at(cl), b.data(), n);
                out.write(done, b.data(), n);
                done += n;
                ctl.report(done, e.size, done, L"Extract file");
                if (done < e.size)
                    cl = next(cl);
            }
            out.flush();
        }
        require(MoveFileExW(partial.c_str(), dest.c_str(), MOVEFILE_WRITE_THROUGH) != 0,
                L"Commit extracted file failed");
    }
};
class IsoBrowser : public Browser {
    Reader& r_;
    u64 base_, length_;
    bool joliet_ = false;
    u64 root_ = 0;
    std::map<u64, u64> dirs_;
    std::wstring name(const u8* p, u32 n) {
        std::wstring s;
        if (joliet_) {
            require(n % 2 == 0, L"Invalid Joliet filename");
            for (u32 i = 0; i < n; i += 2)
                s += wchar_t(u16(p[i]) << 8 | p[i + 1]);
        } else
            for (u32 i = 0; i < n; i++)
                s += wchar_t(p[i]);
        auto semi = s.rfind(L';');
        if (semi != s.npos)
            s.resize(semi);
        if (!s.empty() && s.back() == L'.')
            s.pop_back();
        return safeName(s);
    }

  public:
    IsoBrowser(Reader& r, const Partition& p) : r_(r), base_(p.offset), length_(p.length) {
        std::vector<u8> chosen;
        for (u32 sec = 16; sec < 80; sec++) {
            std::vector<u8> b(2048);
            r.read(base_ + mul(sec, 2048), b.data(), 2048);
            require(!memcmp(b.data() + 1, "CD001", 5), L"Invalid ISO volume descriptor");
            if (b[0] == 255)
                break;
            if (b[0] == 1 && chosen.empty())
                chosen = b;
            if (b[0] == 2 && b[88] == '%' && b[89] == '/' && (b[90] == '@' || b[90] == 'C' || b[90] == 'E')) {
                chosen = b;
                joliet_ = true;
            }
        }
        require(!chosen.empty(), L"ISO descriptor not found");
        require(le16(chosen.data() + 128) == 2048, L"Only 2048-byte ISO blocks are supported");
        auto rec = chosen.data() + 156;
        root_ = mul(le32(rec + 2), 2048);
        u64 n = le32(rec + 10);
        require(root_ <= length_ && n <= length_ - root_, L"ISO root bounds");
        dirs_[root_] = n;
    }
    u64 root() const override {
        return root_;
    }
    std::vector<Entry> list(u64 id) override {
        require(dirs_.count(id) > 0, L"Unknown ISO directory");
        u64 size = dirs_[id];
        require(size <= 64 * 1024 * 1024, L"ISO directory too large");
        std::vector<u8> b((size_t)size);
        r_.read(base_ + id, b.data(), (u32)size);
        std::vector<Entry> out;
        for (size_t at = 0; at < b.size();) {
            u8 len = b[at];
            if (!len) {
                at = (at / 2048 + 1) * 2048;
                continue;
            }
            require(len >= 34 && len <= b.size() - at, L"ISO directory record bounds");
            auto p = b.data() + at;
            u32 namelen = p[32];
            require(33 + namelen <= len, L"ISO filename bounds");
            if (!(namelen == 1 && p[33] <= 1)) {
                require((p[25] & 0x80) == 0, L"ISO multi-extent files are not supported by this browser");
                Entry e;
                e.name = name(p + 33, namelen);
                e.id = mul(le32(p + 2), 2048);
                e.size = le32(p + 10);
                e.directory = (p[25] & 2) != 0;
                require(e.id <= length_ && e.size <= length_ - e.id, L"ISO extent outside image");
                if (e.directory)
                    dirs_[e.id] = e.size;
                out.push_back(e);
            }
            at += len;
        }
        return out;
    }
    void extract(const Entry& e, const std::wstring& dest, Control& ctl) override {
        require(!e.directory, L"Select a file");
        safeName(e.name);
        ensureSpace(dest, e.size);
        require(GetFileAttributesW(dest.c_str()) == INVALID_FILE_ATTRIBUTES, L"Destination already exists");
        auto partial = dest + L".partial";
        {
            File f(partial, true, true);
            std::vector<u8> b(4 * 1024 * 1024);
            for (u64 p = 0; p < e.size;) {
                u32 n = (u32)std::min<u64>(b.size(), e.size - p);
                r_.read(base_ + e.id + p, b.data(), n);
                f.write(p, b.data(), n);
                p += n;
                ctl.report(p, e.size, p, L"Extract file");
            }
            f.flush();
        }
        require(MoveFileExW(partial.c_str(), dest.c_str(), MOVEFILE_WRITE_THROUGH) != 0,
                L"Cannot commit extracted file");
    }
};
std::unique_ptr<Browser> browse(Reader& r, const Partition& p) {
    if (p.fs == L"FAT16" || p.fs == L"FAT32")
        return std::make_unique<FatBrowser>(r, p);
    if (p.fs == L"ISO9660")
        return std::make_unique<IsoBrowser>(r, p);
    throw Error(L"File browsing supports FAT16, FAT32 and ISO 9660 / Joliet. This filesystem is not "
                L"supported by the built-in browser.");
}
} // namespace usb
