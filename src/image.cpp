#include "common.hpp"
#include "zlib.h"
#include "zstd.h"
#include <cstring>

namespace usb {
static constexpr u32 CHUNK = 4 * 1024 * 1024, HEADER = 256, RECORD = 64;
static bool ends(const std::wstring& s, const std::wstring& e) {
    auto l = lower(s);
    return l.size() >= e.size() && l.substr(l.size() - e.size()) == e;
}
class CompressedReader : public Reader {
    File f_;
    bool gz_;
    u64 source_ = 0, pos_ = 0, length_ = 0;
    std::vector<u8> in_;
    size_t ip_ = 0, have_ = 0;
    z_stream z_{};
    ZSTD_DStream* zs_ = nullptr;
    bool ended_ = false;
    Control* ctl_;
    void reset() {
        if (gz_) {
            inflateEnd(&z_);
            z_ = {};
            require(inflateInit2(&z_, 31) == Z_OK, L"gzip init failed");
        } else
            require(!ZSTD_isError(ZSTD_initDStream(zs_)), L"zstd init failed");
        source_ = pos_ = 0;
        have_ = ip_ = 0;
        ended_ = false;
    }
    u32 pull(void* p, u32 n) {
        u32 done = 0;
        while (done < n && !ended_) {
            if (ctl_)
                ctl_->checkpoint();
            if (ip_ == have_ && source_ < f_.size()) {
                have_ = (size_t)std::min<u64>(in_.size(), f_.size() - source_);
                f_.read(source_, in_.data(), (u32)have_);
                source_ += have_;
                ip_ = 0;
            }
            size_t used = 0, out = 0;
            if (gz_) {
                z_.next_in = in_.data() + ip_;
                z_.avail_in = (uInt)(have_ - ip_);
                z_.next_out = (Bytef*)p + done;
                z_.avail_out = n - done;
                int r = inflate(&z_, Z_NO_FLUSH);
                require(r == Z_OK || r == Z_STREAM_END, L"Corrupt/truncated gzip stream");
                used = (have_ - ip_) - z_.avail_in;
                out = (n - done) - z_.avail_out;
                if (r == Z_STREAM_END)
                    ended_ = true;
            } else {
                ZSTD_inBuffer i{in_.data() + ip_, have_ - ip_, 0};
                ZSTD_outBuffer o{(u8*)p + done, n - done, 0};
                size_t r = ZSTD_decompressStream(zs_, &o, &i);
                require(!ZSTD_isError(r), L"Corrupt zstd stream: " + wide(ZSTD_getErrorName(r)));
                used = i.pos;
                out = o.pos;
                if (r == 0)
                    ended_ = true;
            }
            ip_ += used;
            done += (u32)out;
            pos_ = add(pos_, out);
            require(used || out || ended_, L"Truncated compressed image");
            if (ended_)
                require(source_ == f_.size() && ip_ == have_,
                        L"Trailing bytes or concatenated compressed frames are not supported");
        }
        return done;
    }

  public:
    CompressedReader(const std::wstring& p, bool gz, Control* ctl) : f_(p), gz_(gz), in_(CHUNK), ctl_(ctl) {
        if (!gz_)
            zs_ = ZSTD_createDStream();
        require(gz_ || zs_, L"zstd allocation failed");
        try {
            reset();
            std::vector<u8> b(CHUNK);
            while (!ended_) {
                pull(b.data(), CHUNK);
                if (ctl_)
                    ctl_->report(source_, f_.size(), pos_, L"Scan compressed image");
            }
            length_ = pos_;
            reset();
        } catch (...) {
            if (gz_)
                inflateEnd(&z_);
            if (zs_)
                ZSTD_freeDStream(zs_);
            throw;
        }
    }
    ~CompressedReader() {
        if (gz_)
            inflateEnd(&z_);
        if (zs_)
            ZSTD_freeDStream(zs_);
    }
    u64 size() const override {
        return length_;
    }
    u64 storedSize() const override {
        return f_.size();
    }
    std::wstring format() const override {
        return gz_ ? L"IMG.GZ" : L"IMG.ZST";
    }
    void read(u64 off, void* p, u32 n) override {
        require(off <= length_ && n <= length_ - off, L"Compressed image range");
        if (off < pos_)
            reset();
        std::vector<u8> skip;
        if (off > pos_)
            skip.resize(CHUNK);
        while (pos_ < off) {
            u32 c = (u32)std::min<u64>(CHUNK, off - pos_);
            require(pull(skip.data(), c) == c, L"Truncated compressed image");
        }
        require(pull(p, n) == n, L"Truncated compressed image");
    }
};
struct SbuIndex {
    u64 offset = 0, file = 0;
    u32 length = 0, stored = 0;
};
class SbuReader : public Reader {
    File f_;
    u64 length_ = 0, bad_ = 0;
    u32 sector_ = 512;
    bool compact_ = false;
    std::vector<SbuIndex> index_;
    size_t cached_ = SIZE_MAX;
    std::vector<u8> cache_;
    void load(size_t i) {
        if (cached_ == i)
            return;
        auto& x = index_[i];
        u8 h[RECORD];
        f_.read(x.file, h, RECORD);
        require(le32(h + 60) == crc(h, 60), L"SBU record header checksum");
        std::vector<u8> b(x.stored);
        f_.read(x.file + RECORD, b.data(), x.stored);
        cache_.resize(x.length);
        u32 codec = le32(h + 16);
        if (codec == 0) {
            require(x.stored == x.length, L"SBU raw block length");
            memcpy(cache_.data(), b.data(), x.length);
        } else {
            require(codec == 1, L"Unsupported SBU codec");
            auto n = ZSTD_decompress(cache_.data(), cache_.size(), b.data(), b.size());
            require(!ZSTD_isError(n) && n == x.length, L"SBU decompression failed");
        }
        auto digest = sha256(cache_.data(), x.length);
        require(memcmp(digest.data(), h + 24, 32) == 0,
                L"SBU block SHA-256 mismatch @ " + std::to_wstring(x.offset));
        cached_ = i;
    }

  public:
    explicit SbuReader(const std::wstring& p) : f_(p) {
        u8 h[HEADER];
        require(f_.size() >= HEADER, L"Truncated SBU header");
        f_.read(0, h, HEADER);
        require(memcmp(h, "SBUIMG1\0", 8) == 0 && le32(h + 8) == 1 && le32(h + 12) == HEADER,
                L"Unsupported SBU version");
        require(le32(h + 252) == crc(h, 252), L"SBU header checksum mismatch");
        require((le32(h + 16) & 1) != 0 && (le32(h + 16) & ~7u) == 0,
                L"SBU image is unfinished or has unknown flags");
        compact_ = (le32(h + 16) & 2) != 0;
        length_ = le64(h + 24);
        sector_ = le32(h + 32);
        bad_ = le64(h + 64);
        u64 count = le64(h + 40), at = le64(h + 48), len = le64(h + 56);
        require(length_ > 0 && sector_ >= 512 && sector_ <= 65536 && (sector_ & (sector_ - 1)) == 0 &&
                    length_ % sector_ == 0,
                L"Invalid SBU geometry");
        require(count <= 4 * 1024 * 1024 && len == mul(count, 24) && at >= HEADER && at <= f_.size() &&
                    len == f_.size() - at,
                L"Invalid SBU index bounds");
        std::vector<u8> idx((size_t)len);
        f_.read(at, idx.data(), (u32)idx.size());
        auto sum = sha256(idx.data(), (u32)idx.size());
        require(memcmp(h + 80, sum.data(), 32) == 0, L"SBU index SHA-256 mismatch");
        u64 end = 0, fileEnd = HEADER;
        for (u64 i = 0; i < count; i++) {
            const u8* q = idx.data() + i * 24;
            SbuIndex x{le64(q), le64(q + 8), le32(q + 16), le32(q + 20)};
            require(x.length && x.length <= 16 * 1024 * 1024 && x.stored &&
                        x.stored <= ZSTD_compressBound(x.length) && x.offset >= end &&
                        (compact_ || x.offset == end) && x.offset <= length_ &&
                        x.length <= length_ - x.offset && x.offset % sector_ == 0 && x.length % sector_ == 0,
                    L"Invalid SBU extent");
            require(x.file == fileEnd && x.file <= at && RECORD + x.stored <= at - x.file,
                    L"Invalid SBU payload bounds");
            u8 rh[RECORD];
            f_.read(x.file, rh, RECORD);
            require(le64(rh) == x.offset && le32(rh + 8) == x.length && le32(rh + 12) == x.stored &&
                        le32(rh + 60) == crc(rh, 60) && le32(rh + 20) <= 1,
                    L"Invalid SBU record/index mapping");
            index_.push_back(x);
            end = x.offset + x.length;
            fileEnd = x.file + RECORD + x.stored;
        }
        require(fileEnd == at, L"Unindexed SBU payload");
        require(compact_ || end == length_, L"Full SBU contains missing ranges");
        require(bad_ <= length_ && ((le32(h + 16) & 4) != 0) == (bad_ != 0), L"Invalid SBU damage metadata");
    }
    u64 size() const override {
        return length_;
    }
    u32 sector() const override {
        return sector_;
    }
    u64 badBytes() const override {
        return bad_;
    }
    u64 storedSize() const override {
        return f_.size();
    }
    std::wstring format() const override {
        return L"SBU v1";
    }
    bool compact() const override {
        return compact_;
    }
    void read(u64 off, void* p, u32 n) override {
        require(off <= length_ && n <= length_ - off, L"SBU read bounds");
        memset(p, 0, n);
        u64 end = off + n;
        auto it = std::lower_bound(index_.begin(), index_.end(), off,
                                   [](const SbuIndex& x, u64 o) { return x.offset + x.length <= o; });
        for (; it != index_.end() && it->offset < end; ++it) {
            size_t i = (size_t)(it - index_.begin());
            load(i);
            u64 begin = std::max(off, it->offset), finish = std::min(end, it->offset + it->length);
            memcpy((u8*)p + begin - off, cache_.data() + begin - it->offset, (size_t)(finish - begin));
        }
    }
};
class DamageReader : public Reader {
    std::unique_ptr<Reader> source_;
    u64 bad_ = 0;

  public:
    DamageReader(std::unique_ptr<Reader> source, const std::wstring& map) : source_(std::move(source)) {
        std::wistringstream in(readText(map));
        std::wstring line;
        require(bool(std::getline(in, line)) && (line == L"offset,length" || line == L"offset,length\r"),
                L"Invalid damage map header");
        u64 end = 0;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == L'\r')
                line.pop_back();
            if (line.empty())
                continue;
            auto comma = line.find(L',');
            require(comma != line.npos, L"Invalid damage map entry");
            size_t used = 0;
            u64 offset = std::stoull(line.substr(0, comma), &used);
            require(used == comma, L"Invalid damage map offset");
            auto lengthText = line.substr(comma + 1);
            u64 length = std::stoull(lengthText, &used);
            require(used == lengthText.size() && length && offset >= end && offset <= source_->size() &&
                        length <= source_->size() - offset && offset % source_->sector() == 0 &&
                        length % source_->sector() == 0,
                    L"Damage map range is outside image");
            end = offset + length;
            bad_ = add(bad_, length);
        }
    }
    u64 size() const override {
        return source_->size();
    }
    u32 sector() const override {
        return source_->sector();
    }
    u64 storedSize() const override {
        return source_->storedSize();
    }
    std::wstring format() const override {
        return source_->format();
    }
    u64 badBytes() const override {
        return bad_;
    }
    void read(u64 off, void* p, u32 n) override {
        source_->read(off, p, n);
    }
};
static std::unique_ptr<Reader> withDamageMap(std::unique_ptr<Reader> r, const std::wstring& path) {
    auto map = path + L".bad.csv";
    if (GetFileAttributesW(map.c_str()) != INVALID_FILE_ATTRIBUTES)
        return std::make_unique<DamageReader>(std::move(r), map);
    return r;
}
std::unique_ptr<Reader> openImage(const std::wstring& path, Control* ctl) {
    File f(path);
    u8 magic[8]{};
    if (f.size() >= 8)
        f.read(0, magic, 8);
    if (memcmp(magic, "SBUIMG1\0", 8) == 0)
        return std::make_unique<SbuReader>(path);
    if (magic[0] == 0x1f && magic[1] == 0x8b)
        return withDamageMap(std::make_unique<CompressedReader>(path, true, ctl), path);
    if (le32(magic) == 0xfd2fb528)
        return withDamageMap(std::make_unique<CompressedReader>(path, false, ctl), path);
    require(!ends(path, L".sbu") && !ends(path, L".gz") && !ends(path, L".zst"),
            L"Image extension does not match its format");
    return withDamageMap(std::make_unique<RawReader>(path), path);
}
class Writer {
  public:
    virtual ~Writer() = default;
    virtual void write(u64 off, const void* p, u32 n, bool bad) = 0;
    virtual u64 finish(u64 bad) = 0;
    virtual u64 stored() const = 0;
};
class RawWriter : public Writer {
    File f_;

  public:
    RawWriter(const std::wstring& p, u64 length, bool resume) : f_(p, true, !resume) {
        if (!resume)
            f_.resize(length);
    }
    void write(u64 o, const void* p, u32 n, bool) override {
        f_.write(o, p, n);
    }
    u64 finish(u64) override {
        f_.flush();
        return f_.size();
    }
    u64 stored() const override {
        return f_.size();
    }
};
class SbuWriter : public Writer {
    File f_;
    u64 size_, at_ = HEADER;
    u32 sector_;
    bool compact_;
    int level_;
    std::vector<SbuIndex> index_;
    void header(bool complete, u64 bad, u64 indexAt, u64 indexLen, const std::vector<u8>& sum) {
        u8 h[HEADER]{};
        memcpy(h, "SBUIMG1\0", 8);
        put32(h + 8, 1);
        put32(h + 12, HEADER);
        put32(h + 16, (complete ? 1u : 0) | (compact_ ? 2u : 0) | (bad ? 4u : 0));
        put64(h + 24, size_);
        put32(h + 32, sector_);
        put32(h + 36, CHUNK);
        put64(h + 40, index_.size());
        put64(h + 48, indexAt);
        put64(h + 56, indexLen);
        put64(h + 64, bad);
        if (sum.size() == 32)
            memcpy(h + 80, sum.data(), 32);
        put32(h + 252, crc(h, 252));
        f_.write(0, h, HEADER);
    }

  public:
    SbuWriter(const std::wstring& p, u64 size, u32 sector, int level, bool compact)
        : f_(p, true, true), size_(size), sector_(sector), compact_(compact), level_(level) {
        header(false, 0, 0, 0, {});
    }
    void write(u64 o, const void* p, u32 n, bool bad) override {
        require(index_.size() < 4 * 1024 * 1024, L"Too many SBU blocks");
        std::vector<u8> b;
        u32 codec = 0, stored = n;
        if (level_) {
            b.resize(ZSTD_compressBound(n));
            size_t z = ZSTD_compress(b.data(), b.size(), p, n, level_);
            require(!ZSTD_isError(z), L"SBU compression failed");
            if (z < n) {
                stored = (u32)z;
                codec = 1;
            }
        }
        u8 h[RECORD]{};
        put64(h, o);
        put32(h + 8, n);
        put32(h + 12, stored);
        put32(h + 16, codec);
        put32(h + 20, bad ? 1 : 0);
        auto sum = sha256(p, n);
        memcpy(h + 24, sum.data(), 32);
        put32(h + 60, crc(h, 60));
        f_.write(at_, h, RECORD);
        f_.write(at_ + RECORD, codec ? b.data() : p, stored);
        index_.push_back({o, at_, n, stored});
        at_ += RECORD + stored;
    }
    u64 finish(u64 bad) override {
        std::vector<u8> idx(index_.size() * 24);
        for (size_t i = 0; i < index_.size(); i++) {
            auto q = idx.data() + i * 24;
            auto& x = index_[i];
            put64(q, x.offset);
            put64(q + 8, x.file);
            put32(q + 16, x.length);
            put32(q + 20, x.stored);
        }
        f_.write(at_, idx.data(), (u32)idx.size());
        f_.flush();
        header(true, bad, at_, idx.size(), sha256(idx.data(), (u32)idx.size()));
        f_.flush();
        return f_.size();
    }
    u64 stored() const override {
        return f_.size();
    }
};
class CompressedWriter : public Writer {
    File f_;
    bool gz_;
    u64 at_ = 0, pos_ = 0;
    z_stream z_{};
    ZSTD_CStream* zs_ = nullptr;
    std::vector<u8> out_;

  public:
    CompressedWriter(const std::wstring& p, bool gz, int level) : f_(p, true, true), gz_(gz), out_(CHUNK) {
        if (gz_)
            require(deflateInit2(&z_,
                                 level == 0   ? 0
                                 : level == 1 ? 1
                                 : level >= 9 ? 9
                                              : 6,
                                 Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY) == Z_OK,
                    L"gzip init failed");
        else {
            zs_ = ZSTD_createCStream();
            require(zs_ && !ZSTD_isError(ZSTD_initCStream(zs_, level)), L"zstd init failed");
        }
    }
    ~CompressedWriter() {
        if (gz_)
            deflateEnd(&z_);
        if (zs_)
            ZSTD_freeCStream(zs_);
    }
    void pump(const void* p, u32 n, bool finish) {
        if (gz_) {
            z_.next_in = (Bytef*)p;
            z_.avail_in = n;
            int r = Z_OK;
            do {
                z_.next_out = out_.data();
                z_.avail_out = (uInt)out_.size();
                r = deflate(&z_, finish ? Z_FINISH : Z_NO_FLUSH);
                require(r == Z_OK || r == Z_STREAM_END, L"gzip compression failed");
                u32 wrote = (u32)out_.size() - z_.avail_out;
                f_.write(at_, out_.data(), wrote);
                at_ += wrote;
            } while (z_.avail_in || (finish && r != Z_STREAM_END));
        } else {
            ZSTD_inBuffer i{p, n, 0};
            size_t left = 1;
            do {
                ZSTD_outBuffer o{out_.data(), out_.size(), 0};
                left = ZSTD_compressStream2(zs_, &o, &i, finish ? ZSTD_e_end : ZSTD_e_continue);
                require(!ZSTD_isError(left), L"zstd compression failed");
                f_.write(at_, out_.data(), (u32)o.pos);
                at_ += o.pos;
            } while (i.pos < i.size || (finish && left));
        }
    }
    void write(u64 off, const void* p, u32 n, bool) override {
        require(off == pos_, L"Nonsequential compressed stream");
        pump(p, n, false);
        pos_ += n;
    }
    u64 finish(u64) override {
        pump(nullptr, 0, true);
        f_.flush();
        return f_.size();
    }
    u64 stored() const override {
        return at_;
    }
};
static void hashFile(const std::wstring& p, const std::wstring& alg, Control& ctl, Result& result) {
    File f(p);
    Hash h(alg);
    std::vector<u8> b(CHUNK);
    for (u64 o = 0; o < f.size();) {
        u32 n = (u32)std::min<u64>(CHUNK, f.size() - o);
        f.read(o, b.data(), n);
        h.update(b.data(), n);
        o += n;
        ctl.report(o, f.size(), f.size(), L"Hash image");
    }
    result.digest = hex(h.finish());
    saveText(p + L"." + lower(alg), result.digest + L"  " + filename(p) + L"\r\n");
}
static void resilientRead(Reader& source, u64 off, u8* p, u32 n, const Options& o, Control& ctl,
                          std::vector<Range>& bad) {
    try {
        source.read(off, p, n);
        return;
    } catch (const Error&) {
        if (!o.rescue)
            throw;
    }
    u32 sec = source.sector();
    for (u32 at = 0; at < n;) {
        ctl.checkpoint();
        u32 count = std::min(sec, n - at);
        bool ok = false;
        for (u32 retry = 0; retry <= o.retries; retry++) {
            try {
                source.read(off + at, p + at, count);
                ok = true;
                break;
            } catch (const Error&) {
                if (retry < o.retries)
                    Sleep(30);
            }
        }
        if (!ok) {
            memset(p + at, 0, count);
            if (!bad.empty() && bad.back().offset + bad.back().length == off + at)
                bad.back().length += count;
            else
                bad.push_back({off + at, count});
            ctl.errors++;
        }
        at += count;
    }
}
static std::wstring checkpointText(const std::wstring& id, u64 size, u64 done, const std::wstring& sum) {
    return id + L"\n" + std::to_wstring(size) + L"\n" + std::to_wstring(done) + L"\n" + sum + L"\n";
}
Result backup(Reader& source, const std::wstring& output, const Options& o, Control& ctl, bool compact,
              bool resume, const std::wstring& id) {
    require(o.buffer >= 65536 && o.buffer <= 16 * 1024 * 1024 && o.buffer % source.sector() == 0,
            L"Invalid buffer size");
    require(source.size() > 0 && source.size() % source.sector() == 0,
            L"Source length is not sector aligned");
    bool sbu = ends(output, L".sbu"), gz = ends(output, L".gz"), zst = ends(output, L".zst");
    require(!compact || sbu, L"Compact images must use SBU");
    require(!resume || (!sbu && !gz && !zst && !o.rescue),
            L"Resume is available only for full RAW/IMG without rescue mode");
    require(!o.gentle || (!sbu && !gz && !zst), L"Two-pass rescue requires RAW/IMG output");
    std::wstring partial = output + L".partial", cp = output + L".resume";
    u64 begin = 0;
    std::vector<Range> ranges{{0, source.size()}};
    if (compact) {
        std::wstring notes;
        ranges = compactRanges(source, inspect(source), notes);
        saveText(output + L".layout.txt", notes);
    }
    u64 needed = 0;
    for (auto& r : ranges)
        needed = add(needed, r.length);
    ensureSpace(output, resume ? 16 * 1024 * 1024
                               : (sbu         ? needed + needed / 64 + 16 * 1024 * 1024
                                  : gz || zst ? source.size() + source.size() / 64 + 16 * 1024 * 1024
                                              : source.size()));
    require(GetFileAttributesW(output.c_str()) == INVALID_FILE_ATTRIBUTES,
            L"Output already exists. Choose a new filename.");
    Hash prefix;
    if (resume) {
        auto text = readText(cp);
        std::wistringstream in(text);
        std::wstring oldId, sizeStr, doneStr, sum;
        std::getline(in, oldId);
        std::getline(in, sizeStr);
        std::getline(in, doneStr);
        std::getline(in, sum);
        require(oldId == id, L"Resume source identity mismatch");
        u64 length = std::stoull(sizeStr);
        begin = std::stoull(doneStr);
        require(length == source.size() && begin <= length && begin % source.sector() == 0,
                L"Invalid resume checkpoint");
        RawReader old(partial);
        require(old.size() == length, L"Partial image length changed");
        std::vector<u8> b(CHUNK), test(CHUNK);
        for (u64 p = 0; p < begin;) {
            u32 n = (u32)std::min<u64>(CHUNK, begin - p);
            old.read(p, b.data(), n);
            source.read(p, test.data(), n);
            require(memcmp(b.data(), test.data(), n) == 0, L"Source content changed since checkpoint");
            prefix.update(b.data(), n);
            p += n;
            ctl.report(p, begin, old.size(), L"Validate resume prefix");
        }
        require(hex(prefix.snapshot()) == sum, L"Partial image prefix checksum mismatch");
    }
    std::unique_ptr<Writer> w;
    if (sbu)
        w = std::make_unique<SbuWriter>(partial, source.size(), source.sector(), o.level, compact);
    else if (gz || zst)
        w = std::make_unique<CompressedWriter>(partial, gz, o.level);
    else
        w = std::make_unique<RawWriter>(partial, source.size(), resume);
    std::vector<u8> b(o.buffer);
    std::vector<Range> bad;
    u64 done = 0, total = needed, lastCP = GetTickCount64();
    auto saveCP = [&](u64 pos) {
        if (sbu || gz || zst || o.rescue)
            return; // Recompute only at durable checkpoints; file/source prefixes are checked again on
                    // resume.
        w->finish(0);
        auto text = checkpointText(id, source.size(), pos, hex(prefix.snapshot()));
        saveText(cp + L".tmp", text);
        require(MoveFileExW((cp + L".tmp").c_str(), cp.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0,
                L"Checkpoint rename failed");
    };
    u64 position = begin;
    try {
        for (auto& r : ranges) {
            for (u64 pos = r.offset; pos < r.offset + r.length;) {
                if (pos < begin) {
                    u64 skip = std::min(begin - pos, r.offset + r.length - pos);
                    pos += skip;
                    done += skip;
                    continue;
                }
                ctl.checkpoint();
                u32 n = (u32)std::min<u64>(o.buffer, r.offset + r.length - pos);
                u64 was = ctl.errors;
                if (o.gentle) {
                    try {
                        source.read(pos, b.data(), n);
                    } catch (const Error&) {
                        memset(b.data(), 0, n);
                        bad.push_back({pos, n});
                    }
                } else
                    resilientRead(source, pos, b.data(), n, o, ctl, bad);
                w->write(pos, b.data(), n, ctl.errors != was);
                prefix.update(b.data(), n);
                pos += n;
                position = pos;
                done += n;
                ctl.report(done, total, w->stored(), L"Create image");
                if (!sbu && !gz && !zst && !o.rescue && GetTickCount64() - lastCP > 30000) {
                    saveCP(position);
                    lastCP = GetTickCount64();
                }
            }
        }
        if (o.gentle) {
            auto retry = bad;
            bad.clear();
            for (auto& r : retry) {
                resilientRead(source, r.offset, b.data(), (u32)r.length, o, ctl, bad);
                w->write(r.offset, b.data(), (u32)r.length, false);
                ctl.report(done, total, w->stored(), L"Retry damaged areas");
            }
        }
    } catch (...) {
        if (!sbu && !gz && !zst && !o.rescue) {
            try {
                saveCP(position);
            } catch (...) {
            }
        }
        throw;
    }
    Result result;
    for (auto& r : bad)
        result.bad = add(result.bad, r.length);
    result.bytes = source.size();
    result.stored = w->finish(result.bad);
    w.reset();
    require(MoveFileExW(partial.c_str(), output.c_str(), MOVEFILE_WRITE_THROUGH) != 0,
            L"Cannot commit image: " + winerr());
    DeleteFileW(cp.c_str());
    if (!bad.empty()) {
        std::wstring map = L"offset,length\r\n";
        for (auto& r : bad)
            map += std::to_wstring(r.offset) + L"," + std::to_wstring(r.length) + L"\r\n";
        saveText(output + L".bad.csv", map);
    }
    hashFile(output, o.hash, ctl, result);
    result.message = result.bad ? L"INCOMPLETE: unreadable data replaced with zero bytes" : L"Image created";
    ctl.report(total, total, result.stored, result.message, true);
    return result;
}
static void relocateGpt(Reader& source, File& target, u64 base, u64 capacity) {
    auto checkedWrite = [&](u64 offset, const void* data, u32 n) {
        target.write(offset, data, n);
        target.flush();
        std::vector<u8> check(n);
        target.read(offset, check.data(), n);
        require(memcmp(check.data(), data, n) == 0, L"GPT relocation verification failed");
    };
    u32 sec = inspect(source).sector;
    if (base || capacity == source.size())
        return;
    std::vector<u8> h(sec);
    if (source.size() < sec * 3ull)
        return;
    source.read(sec, h.data(), sec);
    if (memcmp(h.data(), "EFI PART", 8))
        return;
    u32 len = le32(h.data() + 12), count = le32(h.data() + 80), entry = le32(h.data() + 84);
    require(len >= 92 && len <= sec && count && entry >= 128 && entry <= 4096, L"Invalid GPT header");
    u64 bytes = mul(count, entry);
    require(bytes <= 16 * 1024 * 1024, L"GPT partition table too large");
    u64 sectors = (bytes + sec - 1) / sec, newLast = capacity / sec - 1;
    require(capacity % sec == 0 && newLast > sectors + 2, L"Invalid target GPT geometry");
    std::vector<u8> table((size_t)(sectors * sec));
    source.read(mul(le64(h.data() + 72), sec), table.data(), (u32)table.size());
    u64 backupTable = newLast - sectors;
    put64(h.data() + 32, newLast);
    put64(h.data() + 48, backupTable - 1);
    put32(h.data() + 16, 0);
    put32(h.data() + 16, crc(h.data(), len));
    checkedWrite(sec, h.data(), sec);
    put64(h.data() + 24, newLast);
    put64(h.data() + 32, 1);
    put64(h.data() + 72, backupTable);
    put32(h.data() + 16, 0);
    put32(h.data() + 16, crc(h.data(), len));
    checkedWrite(backupTable * sec, table.data(), (u32)table.size());
    checkedWrite(newLast * sec, h.data(), sec);
    // Erase the obsolete backup header/table, which occupy unallocated sectors after the last partition.
    u64 oldBack = source.size() / sec - 1;
    std::vector<u8> zero((size_t)((sectors + 1) * sec));
    checkedWrite((oldBack - sectors) * sec, zero.data(), (u32)zero.size());
    std::vector<u8> mbr(sec);
    target.read(0, mbr.data(), sec);
    for (int i = 0; i < 4; i++)
        if (mbr[446 + i * 16 + 4] == 0xee)
            put32(mbr.data() + 446 + i * 16 + 12, (u32)std::min<u64>(newLast, 0xffffffff));
    checkedWrite(0, mbr.data(), sec);
}
Result restore(Reader& source, File& target, u64 base, u64 capacity, const Options& o, Control& ctl,
               bool adjustGpt) {
    require(source.size() && source.size() <= capacity && base <= target.size() &&
                capacity <= target.size() - base,
            L"Image does not fit target");
    require(source.size() % source.sector() == 0 && base % source.sector() == 0,
            L"Unaligned image or target");
    auto info = inspect(source);
    require(!base || (info.table != L"MBR" && info.table != L"GPT" && info.table != L"ISO"),
            L"A whole-disk or ISO image cannot be restored inside a partition");
    if (info.table == L"GPT" && capacity != source.size())
        require(adjustGpt && base == 0, L"GPT images require disk restoration with backup header relocation");
    std::vector<u8> b(o.buffer);
    Hash hash(o.hash);
    for (u64 at = 0; at < source.size();) {
        ctl.checkpoint();
        u32 n = (u32)std::min<u64>(b.size(), source.size() - at);
        source.read(at, b.data(), n);
        hash.update(b.data(), n);
        target.write(base + at, b.data(), n);
        at += n;
        ctl.report(at, source.size(), at, L"Write device");
    }
    target.flush();
    Result r;
    r.bytes = source.size();
    r.stored = source.size();
    r.digest = hex(hash.finish());
    if (o.verify) {
        std::vector<u8> check(o.buffer);
        for (u64 at = 0; at < source.size();) {
            u32 n = (u32)std::min<u64>(b.size(), source.size() - at);
            source.read(at, b.data(), n);
            target.read(base + at, check.data(), n);
            if (memcmp(b.data(), check.data(), n)) {
                u32 i = 0;
                while (i < n && b[i] == check[i])
                    i++;
                throw Error(L"Verification mismatch @ " + std::to_wstring(at + i));
            }
            at += n;
            ctl.report(at, source.size(), source.size(), L"Verify written data");
        }
    }
    if (info.table == L"GPT" && capacity != source.size()) {
        relocateGpt(source, target, base, capacity);
        target.flush();
    }
    r.message = L"Write completed";
    ctl.report(source.size(), source.size(), source.size(), r.message, true);
    return r;
}
Result compare(Reader& a, Reader& b, const Options& o, Control& ctl) {
    require(b.size() >= a.size(), L"Comparison target is too small");
    std::vector<u8> x(o.buffer), y(o.buffer);
    Hash h(o.hash);
    for (u64 p = 0; p < a.size();) {
        u32 n = (u32)std::min<u64>(x.size(), a.size() - p);
        a.read(p, x.data(), n);
        b.read(p, y.data(), n);
        if (memcmp(x.data(), y.data(), n)) {
            u32 i = 0;
            while (i < n && x[i] == y[i])
                i++;
            throw Error(L"Data mismatch @ " + std::to_wstring(p + i));
        }
        h.update(x.data(), n);
        p += n;
        ctl.report(p, a.size(), a.size(), L"Compare image and device");
    }
    return {a.size(), a.size(), 0, hex(h.finish()), L"Data matches"};
}
Result verifyImage(const std::wstring& path, const Options& o, Control& ctl) {
    auto r = openImage(path, &ctl);
    auto info = inspect(*r);
    std::vector<u8> b(o.buffer);
    Hash decoded(o.hash);
    for (u64 p = 0; p < r->size();) {
        u32 n = (u32)std::min<u64>(b.size(), r->size() - p);
        r->read(p, b.data(), n);
        decoded.update(b.data(), n);
        p += n;
        ctl.report(p, r->size(), info.stored, L"Validate image data");
    }
    Result result;
    result.bytes = r->size();
    result.bad = info.bad;
    result.digest = hex(decoded.finish());
    result.message = L"Image structure and stream validated";
    File f(path);
    Hash stored(o.hash);
    for (u64 p = 0; p < f.size();) {
        u32 n = (u32)std::min<u64>(b.size(), f.size() - p);
        f.read(p, b.data(), n);
        stored.update(b.data(), n);
        p += n;
        ctl.report(p, f.size(), f.size(), L"Verify stored checksum");
    }
    auto sum = hex(stored.finish());
    auto side = path + L"." + lower(o.hash);
    if (GetFileAttributesW(side.c_str()) != INVALID_FILE_ATTRIBUTES) {
        auto expected = lower(readText(side));
        require(expected.size() >= sum.size() && expected.substr(0, sum.size()) == sum,
                L"Image checksum mismatch");
        result.message = L"Image checksum matches";
    } else
        result.message =
            L"Stream validated. No checksum sidecar was found; original data cannot be confirmed.";
    result.digest = sum;
    result.stored = f.size();
    return result;
}
} // namespace usb
