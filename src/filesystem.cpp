#include "common.hpp"
#include <cstring>

namespace usb {
static std::vector<u8> readAt(Reader& r, u64 at, u32 n) {
    std::vector<u8> b(n);
    r.read(at, b.data(), n);
    return b;
}
static std::wstring detectFs(const u8* b) {
    if (!memcmp(b + 3, "NTFS    ", 8))
        return L"NTFS";
    if (!memcmp(b + 3, "EXFAT   ", 8))
        return L"exFAT";
    if (!memcmp(b + 82, "FAT32   ", 8))
        return L"FAT32";
    if (!memcmp(b + 54, "FAT16   ", 8))
        return L"FAT16";
    if (!memcmp(b + 54, "FAT12   ", 8))
        return L"FAT12";
    return L"Unknown";
}
static void checkParts(ImageInfo& info) {
    auto sorted = info.parts;
    std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.offset < b.offset; });
    u64 end = 0;
    for (auto& p : sorted) {
        require(p.length && p.offset >= end && p.offset <= info.logical &&
                    p.length <= info.logical - p.offset,
                L"Overlapping or out-of-range partitions");
        end = add(p.offset, p.length);
    }
}
ImageInfo inspect(Reader& r) {
    ImageInfo info;
    info.logical = r.size();
    info.stored = r.storedSize();
    info.bad = r.badBytes();
    info.sector = r.sector();
    info.format = r.format();
    info.table = L"None";
    require(r.size() >= 512, L"Image is shorter than one sector");
    auto mbr = readAt(r, 0, 512);
    bool sig = le16(mbr.data() + 510) == 0xaa55;
    auto fs = detectFs(mbr.data());
    if (fs != L"Unknown") {
        info.table = L"Partition";
        info.parts.push_back({1, 0, r.size(), fs});
        return info;
    }
    bool protective = false;
    if (sig)
        for (int j = 0; j < 4; j++)
            if (mbr[446 + j * 16 + 4] == 0xee)
                protective = true;
    if (protective) {
        u32 sec = r.sector();
        auto h = readAt(r, sec, sec);
        if (memcmp(h.data(), "EFI PART", 8) && sec == 512 && r.size() >= 8192) {
            sec = 4096;
            h = readAt(r, sec, sec);
        }
        require(!memcmp(h.data(), "EFI PART", 8), L"Protective MBR without valid GPT header");
        info.sector = sec;
        info.table = L"GPT";
        u32 len = le32(h.data() + 12), count = le32(h.data() + 80), entry = le32(h.data() + 84),
            saved = le32(h.data() + 16);
        require(len >= 92 && len <= sec && le32(h.data() + 8) == 0x10000 && le64(h.data() + 24) == 1,
                L"Invalid GPT header");
        put32(h.data() + 16, 0);
        require(crc(h.data(), len) == saved, L"GPT header CRC mismatch");
        u64 total = mul(count, entry), at = mul(le64(h.data() + 72), sec), last = le64(h.data() + 32),
            firstUsable = le64(h.data() + 40), lastUsable = le64(h.data() + 48);
        require(count && entry >= 128 && entry <= 4096 && total <= 16 * 1024 * 1024 && at >= 2ull * sec &&
                    at <= r.size() && total <= r.size() - at && last < r.size() / sec && lastUsable < last &&
                    firstUsable <= lastUsable,
                L"GPT table bounds");
        auto table = readAt(r, at, (u32)total);
        require(crc(table.data(), table.size()) == le32(h.data() + 88), L"GPT table CRC mismatch");
        auto back = readAt(r, mul(last, sec), sec);
        require(!memcmp(back.data(), "EFI PART", 8) && le32(back.data() + 12) == len &&
                    le64(back.data() + 24) == last && le64(back.data() + 32) == 1,
                L"Invalid GPT backup header");
        u32 backCrc = le32(back.data() + 16);
        put32(back.data() + 16, 0);
        require(crc(back.data(), len) == backCrc, L"GPT backup header CRC mismatch");
        require(!memcmp(back.data() + 56, h.data() + 56, 16) && le64(back.data() + 40) == firstUsable &&
                    le64(back.data() + 48) == lastUsable && le32(back.data() + 80) == count &&
                    le32(back.data() + 84) == entry,
                L"GPT primary/backup metadata mismatch");
        u64 backAt = mul(le64(back.data() + 72), sec);
        require(backAt <= r.size() && total <= r.size() - backAt && add(at, total) <= mul(firstUsable, sec) &&
                    backAt >= mul(lastUsable + 1, sec) && add(backAt, total) <= mul(last, sec),
                L"GPT backup table bounds");
        auto bt = readAt(r, backAt, (u32)total);
        require(bt == table && crc(bt.data(), bt.size()) == le32(back.data() + 88),
                L"GPT backup partition table mismatch");
        for (u32 j = 0; j < count; j++) {
            auto p = table.data() + (size_t)j * entry;
            bool empty = true;
            for (int k = 0; k < 16; k++)
                empty &= p[k] == 0;
            if (empty)
                continue;
            u64 start = le64(p + 32), end = le64(p + 40);
            require(end >= start && start >= firstUsable && end <= lastUsable, L"GPT partition bounds");
            Partition part;
            part.number = j + 1;
            part.offset = mul(start, sec);
            part.length = mul(end - start + 1, sec);
            part.type = L"GPT";
            const u8 efi[16] = {0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
                                0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b};
            part.efi = memcmp(p, efi, 16) == 0;
            for (int k = 0; k < 36 && le16(p + 56 + k * 2); k++)
                part.label += wchar_t(le16(p + 56 + k * 2));
            info.parts.push_back(part);
        }
    } else if (sig) {
        bool any = false;
        for (int j = 0; j < 4; j++)
            if (mbr[446 + j * 16 + 4])
                any = true;
        if (any) {
            info.table = L"MBR";
            for (int j = 0; j < 4; j++) {
                const u8* p = mbr.data() + 446 + j * 16;
                u8 type = p[4];
                if (!type)
                    continue;
                require(p[0] == 0 || p[0] == 0x80, L"Invalid MBR boot flag");
                u64 start = mul(le32(p + 8), r.sector()), length = mul(le32(p + 12), r.sector());
                if (type == 0x05 || type == 0x0f || type == 0x85) {
                    u64 ebr = start;
                    std::set<u64> seen;
                    for (u32 num = 5; num < 133; num++) {
                        require(seen.insert(ebr).second, L"Cyclic extended partition chain");
                        auto e = readAt(r, ebr, 512);
                        require(le16(e.data() + 510) == 0xaa55, L"Invalid EBR");
                        auto q = e.data() + 446;
                        if (q[4]) {
                            Partition part;
                            part.number = num;
                            part.offset = add(ebr, mul(le32(q + 8), r.sector()));
                            part.length = mul(le32(q + 12), r.sector());
                            require(part.offset >= start && part.offset <= start + length &&
                                        part.length <= start + length - part.offset,
                                    L"Logical partition outside extended container");
                            part.type = L"Logical MBR";
                            info.parts.push_back(part);
                        }
                        auto next = e.data() + 462;
                        if (!next[4])
                            break;
                        require(next[4] == 0x05 || next[4] == 0x0f || next[4] == 0x85, L"Invalid EBR link");
                        ebr = add(start, mul(le32(next + 8), r.sector()));
                    }
                } else {
                    Partition part;
                    part.number = j + 1;
                    part.offset = start;
                    part.length = length;
                    part.boot = p[0] == 0x80;
                    part.type = L"MBR " + std::to_wstring(type);
                    info.parts.push_back(part);
                }
            }
        }
    }
    checkParts(info);
    for (auto& p : info.parts) {
        if (p.length >= 512) {
            auto b = readAt(r, p.offset, 512);
            p.fs = detectFs(b.data());
            if (p.label.empty() && (p.fs == L"FAT16" || p.fs == L"FAT32")) {
                int at = p.fs == L"FAT16" ? 43 : 71;
                std::string name((char*)b.data() + at, 11);
                while (!name.empty() && name.back() == ' ')
                    name.pop_back();
                try {
                    p.label = wide(name);
                } catch (...) {
                }
            }
        }
    }
    if (info.parts.empty() && r.size() >= 17 * 2048) {
        auto pvd = readAt(r, 16 * 2048, 2048);
        if (!memcmp(pvd.data() + 1, "CD001", 5)) {
            info.format = L"ISO 9660 / Joliet / UDF";
            info.table = L"ISO";
            Partition p;
            p.number = 1;
            p.length = r.size();
            p.fs = L"ISO9660";
            info.parts.push_back(p);
        }
    }
    return info;
}
std::wstring describe(const ImageInfo& i, bool ru) {
    std::wstring s = (ru ? L"Формат: " : L"Format: ") + i.format + L"\r\n" +
                     (ru ? L"Исходный объём: " : L"Logical size: ") + bytes(i.logical, ru) + L" (" +
                     std::to_wstring(i.logical) + L" B)\r\n" +
                     (ru ? L"Таблица разделов: " : L"Partition table: ") + i.table + L"\r\n" +
                     (ru ? L"Логический сектор: " : L"Logical sector: ") + std::to_wstring(i.sector) +
                     L" B\r\n";
    for (auto& p : i.parts)
        s += L"\r\n#" + std::to_wstring(p.number) + L"  " + p.fs + L"  " + p.label + L"  " +
             bytes(p.length, ru) + L"  @ " + std::to_wstring(p.offset) + (p.boot ? L"  BIOS" : L"") +
             (p.efi ? L"  EFI" : L"");
    return s;
}
struct FsMap {
    u64 cluster = 0, data = 0, count = 0, total = 0;
    std::vector<u8> bits;
};
static FsMap fatMap(Reader& r, const Partition& p) {
    auto b = readAt(r, p.offset, 512);
    u32 sec = le16(b.data() + 11), spc = b[13], reserved = le16(b.data() + 14), fats = b[16],
        root = le16(b.data() + 17);
    u64 sectors = le16(b.data() + 19);
    if (!sectors)
        sectors = le32(b.data() + 32);
    u32 fat = le16(b.data() + 22);
    if (!fat)
        fat = le32(b.data() + 36);
    require((sec == 512 || sec == 1024 || sec == 2048 || sec == 4096) && spc && !(spc & (spc - 1)) &&
                fats >= 1 && fats <= 2 && reserved && fat,
            L"Invalid FAT geometry");
    u64 rootSecs = (root * 32 + sec - 1) / sec, dataSecs = reserved + mul(fats, fat) + rootSecs;
    require(sectors > dataSecs && mul(sectors, sec) <= p.length, L"FAT volume exceeds partition");
    u64 clusters = (sectors - dataSecs) / spc;
    bool f32 = clusters >= 65525;
    require(clusters >= 4085 && clusters <= 0x0ffffff5 &&
                ((f32 && p.fs == L"FAT32") || (!f32 && p.fs == L"FAT16")),
            L"FAT type/cluster count mismatch");
    u64 fatBytes = mul(fat, sec);
    require(fatBytes <= 256 * 1024 * 1024 && mul(clusters + 2, f32 ? 4 : 2) <= fatBytes,
            L"FAT allocation table bounds");
    u32 active = 0;
    if (f32 && (le16(b.data() + 40) & 0x80))
        active = le16(b.data() + 40) & 15;
    require(active < fats, L"Invalid active FAT");
    auto table = readAt(r, p.offset + mul(reserved + mul(active, fat), sec), (u32)fatBytes);
    u32 cleanMask = f32 ? 0x0c000000u : 0xc000u;
    u32 state = f32 ? le32(table.data() + 4) : le16(table.data() + 2);
    require((state & cleanMask) == cleanMask, L"Dirty FAT requires full backup");
    if (fats == 2 && (!f32 || !(le16(b.data() + 40) & 0x80))) {
        auto other = readAt(r, p.offset + mul(reserved + fat, sec), (u32)fatBytes);
        require(other == table, L"FAT copies differ");
    }
    FsMap m;
    m.cluster = mul(sec, spc);
    m.data = mul(dataSecs, sec);
    m.count = clusters;
    m.total = mul(sectors, sec);
    m.bits.resize((size_t)((clusters + 7) / 8));
    for (u64 i = 0; i < clusters; i++) {
        u32 entry = f32 ? le32(table.data() + (i + 2) * 4) & 0x0fffffff : le16(table.data() + (i + 2) * 2);
        if (entry)
            m.bits[(size_t)i / 8] |= u8(1u << (i % 8));
    }
    return m;
}
struct NtRun {
    u64 vcn, lcn, length;
};
static std::vector<NtRun> ntRuns(const u8* p, size_t n, u64 maxClusters) {
    std::vector<NtRun> out;
    u64 vcn = 0;
    int64_t lcn = 0;
    size_t at = 0;
    bool end = false;
    while (at < n) {
        u8 h = p[at++];
        if (!h) {
            end = true;
            break;
        }
        u32 a = h & 15, b = h >> 4;
        require(a && a <= 8 && b && b <= 8 && a + b <= n - at, L"Unsupported NTFS sparse/compressed runs");
        u64 length = 0, delta = 0;
        for (u32 i = 0; i < a; i++)
            length |= u64(p[at + i]) << (i * 8);
        at += a;
        for (u32 i = 0; i < b; i++)
            delta |= u64(p[at + i]) << (i * 8);
        if (b < 8 && (p[at + b - 1] & 0x80))
            delta |= (~0ull) << (b * 8);
        at += b;
        int64_t d = (int64_t)delta;
        u64 magnitude = d < 0 ? 0ull - delta : delta;
        require(d >= 0 ? u64(lcn) <= u64(INT64_MAX) - magnitude : magnitude <= u64(lcn),
                L"NTFS run overflow");
        lcn = d >= 0 ? lcn + (int64_t)magnitude : lcn - (int64_t)magnitude;
        require(length && lcn >= 0 && u64(lcn) <= maxClusters && length <= maxClusters - u64(lcn),
                L"NTFS run outside volume");
        out.push_back({vcn, (u64)lcn, length});
        vcn = add(vcn, length);
        require(out.size() < 1048576, L"NTFS run count limit");
    }
    require(end, L"Unterminated NTFS runlist");
    return out;
}
static void ntFix(std::vector<u8>& record, u32 sector) {
    require(record.size() >= 48 && !memcmp(record.data(), "FILE", 4), L"Invalid NTFS FILE record");
    require((le16(record.data() + 22) & 1) != 0, L"NTFS metadata record is not in use");
    u32 at = le16(record.data() + 4), count = le16(record.data() + 6);
    require(count == record.size() / sector + 1 && at + count * 2 <= record.size(),
            L"Invalid NTFS fixup array");
    u16 sequence = le16(record.data() + at);
    for (u32 i = 1; i < count; i++) {
        u32 end = i * sector - 2;
        require(le16(record.data() + end) == sequence, L"NTFS fixup mismatch");
        record[end] = record[at + i * 2];
        record[end + 1] = record[at + i * 2 + 1];
    }
}
static std::vector<NtRun> ntData(const std::vector<u8>& rec, u64 clusters, u64& size) {
    size_t at = le16(rec.data() + 20);
    u32 used = le32(rec.data() + 24);
    require(used <= rec.size(), L"Invalid NTFS record length");
    while (at + 16 <= used) {
        auto a = rec.data() + at;
        u32 type = le32(a), len = le32(a + 4);
        if (type == 0xffffffff)
            break;
        require(len >= 24 && len <= used - at, L"Invalid NTFS attribute");
        require(type != 0x20, L"NTFS attribute lists require full backup");
        if (type == 0x80 && a[9] == 0) {
            require(a[8] == 1 && len >= 64 && le16(a + 12) == 0 && le64(a + 16) == 0,
                    L"Unsupported NTFS DATA attribute");
            u32 runs = le16(a + 32);
            size = le64(a + 48);
            require(runs >= 64 && runs < len, L"NTFS runlist bounds");
            return ntRuns(a + runs, len - runs, clusters);
        }
        at += len;
    }
    throw Error(L"NTFS DATA attribute not found");
}
static void ntReadRuns(Reader& r, u64 base, u64 cluster, const std::vector<NtRun>& runs, u64 offset,
                       void* dest, u32 n) {
    u32 done = 0;
    for (auto& run : runs) {
        u64 begin = mul(run.vcn, cluster), end = mul(add(run.vcn, run.length), cluster);
        if (offset >= end)
            continue;
        require(offset >= begin, L"NTFS run gap");
        u32 count = (u32)std::min<u64>(n - done, end - offset);
        r.read(add(base, add(mul(run.lcn, cluster), offset - begin)), (u8*)dest + done, count);
        done += count;
        offset += count;
        if (done == n)
            return;
    }
    throw Error(L"NTFS runlist is too short");
}
static FsMap ntfsMap(Reader& r, const Partition& p) {
    auto b = readAt(r, p.offset, 512);
    u32 sec = le16(b.data() + 11), spc = b[13];
    require(sec >= 512 && sec <= 4096 && !(sec & (sec - 1)) && spc && !(spc & (spc - 1)),
            L"Invalid NTFS geometry");
    u64 sectors = le64(b.data() + 40), clusters = sectors / spc, cluster = mul(sec, spc),
        mft = le64(b.data() + 48);
    require(mul(sectors, sec) <= p.length && mft < clusters, L"NTFS volume bounds");
    int8_t rs = (int8_t)b[64];
    u64 record = rs < 0 ? (rs > -24 ? 1ull << (-rs) : 0) : mul((u8)rs, cluster);
    require(record >= 512 && record <= 1024 * 1024 && record % sec == 0, L"NTFS record size");
    auto m = readAt(r, p.offset + mul(mft, cluster), (u32)record);
    ntFix(m, sec);
    u64 mftSize = 0;
    auto mftRuns = ntData(m, clusters, mftSize);
    require(mul(7, record) <= mftSize, L"MFT too small");
    std::vector<u8> volumeRec((size_t)record);
    ntReadRuns(r, p.offset, cluster, mftRuns, mul(3, record), volumeRec.data(), (u32)record);
    ntFix(volumeRec, sec);
    bool volumeInfo = false;
    for (size_t pos = le16(volumeRec.data() + 20); pos + 24 <= volumeRec.size();) {
        const u8* a = volumeRec.data() + pos;
        u32 type = le32(a), len = le32(a + 4);
        if (type == 0xffffffff)
            break;
        require(len >= 24 && len <= volumeRec.size() - pos, L"NTFS volume attribute bounds");
        if (type == 0x70) {
            u32 value = le16(a + 20), length = le32(a + 16);
            require(!a[8] && value >= 24 && length >= 12 && value <= len && length <= len - value,
                    L"NTFS volume information bounds");
            require(!(le16(a + value + 10) & 1), L"Dirty NTFS requires full backup");
            volumeInfo = true;
        }
        pos += len;
    }
    require(volumeInfo, L"NTFS volume flags unavailable");
    std::vector<u8> bitmapRec((size_t)record);
    ntReadRuns(r, p.offset, cluster, mftRuns, mul(6, record), bitmapRec.data(), (u32)record);
    ntFix(bitmapRec, sec);
    u64 bitmapSize = 0;
    auto runs = ntData(bitmapRec, clusters, bitmapSize);
    u64 need = (clusters + 7) / 8;
    require(bitmapSize >= need && need <= 256 * 1024 * 1024, L"NTFS bitmap size limit");
    FsMap map;
    map.cluster = cluster;
    map.count = clusters;
    map.total = mul(sectors, sec);
    map.bits.resize((size_t)need);
    ntReadRuns(r, p.offset, cluster, runs, 0, map.bits.data(), (u32)need);
    require((map.bits[0] & 1) != 0, L"NTFS boot cluster not allocated");
    return map;
}
static FsMap exfatMap(Reader& r, const Partition& p) {
    auto b = readAt(r, p.offset, 512);
    u8 secShift = b[108], clShift = b[109], fats = b[110];
    require(secShift >= 9 && secShift <= 12 && clShift <= 16 && secShift + clShift <= 25 && fats == 1,
            L"Unsupported exFAT geometry / TexFAT");
    u64 sec = 1ull << secShift, cluster = sec << clShift, sectors = le64(b.data() + 72),
        fat = le32(b.data() + 80), fatLen = le32(b.data() + 84), heap = le32(b.data() + 88),
        count = le32(b.data() + 92), root = le32(b.data() + 96);
    require(count && root >= 2 && root < count + 2 && mul(sectors, sec) <= p.length && fat >= 24 && fatLen &&
                heap > fat && mul(count, cluster) <= mul(sectors - heap, sec),
            L"exFAT bounds");
    require(!(le16(b.data() + 106) & 2), L"Dirty exFAT requires full backup");
    auto boot = readAt(r, p.offset, (u32)(12 * sec));
    u32 checksum = 0;
    for (size_t i = 0; i < 11 * sec; i++) {
        if (i == 106 || i == 107 || i == 112)
            continue;
        checksum = ((checksum & 1) ? 0x80000000u : 0) + (checksum >> 1) + boot[i];
    }
    for (size_t i = (size_t)(11 * sec); i < 12 * sec; i += 4)
        require(le32(boot.data() + i) == checksum, L"exFAT boot checksum mismatch");
    u64 fatBytes = mul(fatLen, sec);
    require(fatBytes <= 256 * 1024 * 1024 && mul(count + 2, 4) <= fatBytes, L"exFAT FAT bounds");
    auto table = readAt(r, p.offset + fat * sec, (u32)fatBytes);
    auto chainRead = [&](u64 start, u64 length) {
        require(length <= 256 * 1024 * 1024, L"exFAT bitmap too large");
        std::vector<u8> out((size_t)length);
        std::set<u64> seen;
        u64 cl = start, pos = 0;
        while (pos < length) {
            require(cl >= 2 && cl < count + 2 && seen.insert(cl).second, L"exFAT cluster chain bounds/cycle");
            u32 n = (u32)std::min<u64>(cluster, length - pos);
            r.read(p.offset + heap * sec + (cl - 2) * cluster, out.data() + pos, n);
            pos += n;
            if (pos < length)
                cl = le32(table.data() + cl * 4);
        }
        return out;
    };
    u64 cl = root;
    std::set<u64> seen;
    u64 bitmapCluster = 0, bitmapLength = 0;
    for (u32 loops = 0; loops < 65536; loops++) {
        require(cl >= 2 && cl < count + 2 && seen.insert(cl).second, L"Invalid exFAT root chain");
        auto dir = readAt(r, p.offset + heap * sec + (cl - 2) * cluster, (u32)cluster);
        bool stop = false;
        for (size_t at = 0; at + 32 <= dir.size(); at += 32) {
            if (dir[at] == 0) {
                stop = true;
                break;
            }
            if (dir[at] == 0x81 && (dir[at + 1] & 1) == 0) {
                bitmapCluster = le32(dir.data() + at + 20);
                bitmapLength = le64(dir.data() + at + 24);
            }
        }
        if (stop || bitmapCluster)
            break;
        cl = le32(table.data() + cl * 4);
        if (cl >= 0xfffffff8)
            break;
    }
    require(bitmapCluster && bitmapLength >= (count + 7) / 8, L"exFAT allocation bitmap not found");
    FsMap m;
    m.cluster = cluster;
    m.data = heap * sec;
    m.count = count;
    m.total = sectors * sec;
    m.bits = chainRead(bitmapCluster, bitmapLength);
    return m;
}
static std::vector<Range> merge(std::vector<Range> v) {
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.offset < b.offset; });
    std::vector<Range> out;
    for (auto& r : v) {
        if (!r.length)
            continue;
        if (!out.empty() && r.offset <= out.back().offset + out.back().length) {
            u64 end = std::max(out.back().offset + out.back().length, r.offset + r.length);
            out.back().length = end - out.back().offset;
        } else
            out.push_back(r);
    }
    return out;
}
std::vector<Range> compactRanges(Reader& r, const ImageInfo& info, std::wstring& notes) {
    std::vector<Range> ranges;
    auto parts = info.parts;
    std::sort(parts.begin(), parts.end(), [](auto& a, auto& b) { return a.offset < b.offset; });
    u64 end = 0;
    for (auto& p : parts) {
        if (p.offset > end)
            ranges.push_back({end, p.offset - end});
        try {
            FsMap m;
            if (p.fs == L"FAT16" || p.fs == L"FAT32")
                m = fatMap(r, p);
            else if (p.fs == L"NTFS")
                m = ntfsMap(r, p);
            else if (p.fs == L"exFAT")
                m = exfatMap(r, p);
            else
                throw Error(L"Unknown or encrypted filesystem");
            require(m.data <= p.length && mul(m.count, m.cluster) <= p.length - m.data,
                    L"Allocation bitmap outside partition");
            ranges.push_back({p.offset, m.data});
            u64 run = 0;
            bool active = false;
            for (u64 i = 0; i <= m.count; i++) {
                bool used = i < m.count && ((m.bits[(size_t)i / 8] >> (i % 8)) & 1);
                if (used && !active) {
                    run = i;
                    active = true;
                }
                if (!used && active) {
                    ranges.push_back({p.offset + m.data + run * m.cluster, (i - run) * m.cluster});
                    active = false;
                }
            }
            u64 tail = m.data + m.count * m.cluster;
            if (tail < p.length)
                ranges.push_back({p.offset + tail, p.length - tail});
            notes += L"#" + std::to_wstring(p.number) + L" " + p.fs + L": allocation bitmap used\r\n";
        } catch (const Error& e) {
            ranges.push_back({p.offset, p.length});
            notes += L"#" + std::to_wstring(p.number) + L" " + p.fs + L": FULL COPY - " + e.wide + L"\r\n";
        }
        end = p.offset + p.length;
    }
    if (end < r.size())
        ranges.push_back({end, r.size() - end});
    notes += L"Unallocated filesystem clusters are omitted. Deleted files cannot be recovered from this "
             L"image. Disk gaps and unknown partitions are copied in full.\r\n";
    for (auto& x : ranges) {
        u64 end = add(x.offset, x.length);
        x.offset = x.offset / info.sector * info.sector;
        end = std::min(r.size(), mul((add(end, info.sector - 1)) / info.sector, info.sector));
        x.length = end - x.offset;
    }
    return merge(ranges);
}
} // namespace usb
