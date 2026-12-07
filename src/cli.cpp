#include "common.hpp"
#include <iostream>
#include <cstring>

namespace usb {
static std::wstring arg(const std::vector<std::wstring>& a, const std::wstring& key,
                        const std::wstring& def = L"") {
    for (size_t i = 0; i + 1 < a.size(); i++)
        if (a[i] == key)
            return a[i + 1];
    return def;
}
static bool has(const std::vector<std::wstring>& a, const std::wstring& key) {
    return std::find(a.begin(), a.end(), key) != a.end();
}
static void regular(const std::wstring& path) {
    auto p = path;
    std::replace(p.begin(), p.end(), L'/', L'\\');
    require(p.rfind(L"\\\\.\\", 0) != 0 && p.rfind(L"\\\\?\\", 0) != 0 && p.rfind(L"\\??\\", 0) != 0,
            L"Device paths are forbidden in file-only commands");
}
static void print(const std::wstring& s) {
    auto b = utf8(s + L"\n");
    DWORD n;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b.data(), (DWORD)b.size(), &n, nullptr);
}
static void result(const Result& r) {
    print(L"bytes=" + std::to_wstring(r.bytes) + L"\nstored=" + std::to_wstring(r.stored) + L"\nbad=" +
          std::to_wstring(r.bad) + L"\nhash=" + r.digest + L"\n" + r.message);
}
int cli(const std::vector<std::wstring>& a) {
    try {
        require(a.size() >= 2, L"Missing command");
        Control ctl;
        Options o;
        o.level = std::stoi(arg(a, L"--level", L"3"));
        o.hash = arg(a, L"--algorithm", L"SHA256");
        o.verify = !has(a, L"--no-verify");
        o.rescue = has(a, L"--rescue");
        o.gentle = has(a, L"--gentle");
        auto cmd = a[1];
        if (cmd == L"--help") {
            print(L"SoftBlog USB Image 1.0.1\n--devices\n--info IMAGE\n--verify IMAGE [--algorithm "
                  L"SHA256|SHA512|SHA1|MD5]\n--hash IMAGE [--algorithm "
                  L"SHA256|SHA512|SHA1|MD5]\n--backup-file INPUT OUTPUT [--compact] [--level 0|1|3|9] "
                  L"[--resume]\n--restore-file IMAGE NEWFILE [--capacity BYTES]\n--compare-file IMAGE "
                  L"FILE\n--list-files IMAGE [--partition N] [--directory ID]\n--extract-file IMAGE DEST "
                  L"--entry NAME [--partition N] [--directory ID]\n--iso FOLDER OUTPUT [--label NAME] "
                  L"[--systems 1|3|4|7] [--boot FILE]\n--backup-usb NUMBER OUTPUT --identity ID [--partition "
                  L"N] [--compact]\n--restore-usb NUMBER IMAGE --identity ID --erase ERASE [--partition "
                  L"N]\n--compare-usb NUMBER IMAGE --identity ID\nPhysical writes always require exact "
                  L"identity, USB-only validation and exclusive volume locks.\nFile-only commands reject "
                  L"Windows device paths and only create new destinations.");
            return 0;
        }
        if (cmd == L"--devices") {
            print(isAdmin() ? L"administrator=yes" : L"administrator=no");
            for (auto& d : disks()) {
                print(L"\n" + d.caption() + L"\nidentity=" + d.identity() + L"\nprotected=" +
                      std::to_wstring(d.protectedDisk) + L"\nserial=" + d.serial + L"\nsize=" +
                      std::to_wstring(d.size));
                for (auto& p : d.parts)
                    print(L"partition=" + std::to_wstring(p.number) + L" offset=" +
                          std::to_wstring(p.offset) + L" length=" + std::to_wstring(p.length) + L" fs=" +
                          p.fs + L" letter=" + p.letter);
            }
            return 0;
        }
        require(a.size() >= 3, L"Missing input");
        if (cmd == L"--info") {
            regular(a[2]);
            auto r = openImage(a[2], &ctl);
            print(describe(inspect(*r)));
            return 0;
        }
        if (cmd == L"--verify") {
            regular(a[2]);
            auto r = verifyImage(a[2], o, ctl);
            result(r);
            return r.bad ? 3 : 0;
        }
        if (cmd == L"--hash") {
            regular(a[2]);
            File f(a[2]);
            Hash h(o.hash);
            std::vector<u8> b(o.buffer);
            for (u64 p = 0; p < f.size();) {
                u32 n = (u32)std::min<u64>(b.size(), f.size() - p);
                f.read(p, b.data(), n);
                h.update(b.data(), n);
                p += n;
            }
            print(hex(h.finish()));
            return 0;
        }
        if (cmd == L"--backup-file") {
            require(a.size() >= 4, L"Missing output");
            regular(a[2]);
            regular(a[3]);
            RawReader r(a[2], 0, 0, (u32)std::stoul(arg(a, L"--sector", L"512")));
            auto x = backup(r, a[3], o, ctl, has(a, L"--compact"), has(a, L"--resume"), L"FILE:" + a[2]);
            result(x);
            return x.bad ? 3 : 0;
        }
        if (cmd == L"--restore-file") {
            require(a.size() >= 4, L"Missing output");
            regular(a[2]);
            regular(a[3]);
            auto r = openImage(a[2], &ctl);
            u64 capacity = std::stoull(arg(a, L"--capacity", std::to_wstring(r->size())));
            require(capacity >= r->size(), L"Target is smaller than source");
            ensureSpace(a[3], capacity);
            File target(a[3], true, true);
            target.resize(capacity);
            result(restore(*r, target, 0, capacity, o, ctl, true));
            return 0;
        }
        if (cmd == L"--compare-file") {
            require(a.size() >= 4, L"Missing target");
            regular(a[2]);
            regular(a[3]);
            auto r = openImage(a[2], &ctl);
            RawReader target(a[3]);
            result(compare(*r, target, o, ctl));
            return 0;
        }
        if (cmd == L"--list-files" || cmd == L"--extract-file") {
            regular(a[2]);
            auto r = openImage(a[2], &ctl);
            auto info = inspect(*r);
            u32 part = (u32)std::stoul(arg(a, L"--partition", L"1"));
            auto it =
                std::find_if(info.parts.begin(), info.parts.end(), [&](auto& p) { return p.number == part; });
            require(it != info.parts.end(), L"Partition not found");
            auto browser = browse(*r, *it);
            u64 dir = std::stoull(arg(a, L"--directory", std::to_wstring(browser->root())));
            auto entries = browser->list(dir);
            if (cmd == L"--list-files") {
                print(L"directory=" + std::to_wstring(dir));
                for (auto& e : entries)
                    print((e.directory ? L"D " : L"F ") + std::to_wstring(e.id) + L" " +
                          std::to_wstring(e.size) + L" " + e.name);
            } else {
                require(a.size() >= 4, L"Missing extraction path");
                regular(a[3]);
                auto name = arg(a, L"--entry");
                auto e =
                    std::find_if(entries.begin(), entries.end(), [&](auto& x) { return x.name == name; });
                require(e != entries.end(), L"Entry not found");
                browser->extract(*e, a[3], ctl);
                print(L"Extracted " + e->name);
            }
            return 0;
        }
        if (cmd == L"--iso") {
            require(a.size() >= 4, L"Missing ISO output");
            regular(a[2]);
            regular(a[3]);
            createIso({a[2]}, a[3], arg(a, L"--label", L"SOFTBLOG"), std::stoi(arg(a, L"--systems", L"7")),
                      arg(a, L"--boot"), ctl);
            print(L"ISO created");
            return 0;
        }
        if (cmd == L"--backup-usb" || cmd == L"--restore-usb" || cmd == L"--compare-usb") {
            require(a.size() >= 4, L"Missing image path");
            regular(a[3]);
            u32 number = (u32)std::stoul(a[2]);
            auto all = disks();
            auto found = std::find_if(all.begin(), all.end(), [&](auto& d) { return d.number == number; });
            require(found != all.end(), L"USB disk not found");
            Disk d = *found;
            require(arg(a, L"--identity") == d.identity(), L"Explicit device identity is required");
            bool write = cmd == L"--restore-usb";
            d = revalidate(d, write);
            rejectSameDisk(a[3], d);
            if (write)
                require(arg(a, L"--erase") == L"ERASE", L"--erase ERASE is required");
            u64 base = 0, length = d.size;
            auto part = arg(a, L"--partition");
            if (!part.empty()) {
                auto it = std::find_if(d.parts.begin(), d.parts.end(),
                                       [&](auto& p) { return p.number == std::stoul(part); });
                require(it != d.parts.end(), L"Partition not found");
                base = it->offset;
                length = it->length;
            }
            if (write) {
                require(isAdmin(), L"Administrator privileges required");
                auto r = openImage(a[3], &ctl);
                require(inspect(*r).sector == d.logical, L"Logical sector size mismatch");
                require(r->size() <= length, L"Target is smaller than image");
                auto preflight = verifyImage(a[3], o, ctl);
                require(!preflight.bad || has(a, L"--allow-incomplete"),
                        L"Image contains unreadable source sectors; explicit --allow-incomplete is required");
                VolumeLocks locks(d, true);
                d = revalidate(d, true);
                File target(d.interfacePath, true);
                require(target.size() == d.size, L"Device capacity changed after confirmation");
                result(restore(*r, target, base, length, o, ctl, base == 0));
                DWORD n;
                require(DeviceIoControl(target.handle(), IOCTL_DISK_UPDATE_PROPERTIES, nullptr, 0, nullptr, 0,
                                        &n, nullptr) != 0,
                        L"Cannot refresh partition information");
            } else {
                VolumeLocks locks(d, false);
                RawReader r(d.interfacePath, base, length, d.logical);
                if (cmd == L"--backup-usb")
                    result(
                        backup(r, a[3], o, ctl, has(a, L"--compact"), has(a, L"--resume"),
                               d.identity() + L"|" + std::to_wstring(base) + L"|" + std::to_wstring(length)));
                else {
                    auto image = openImage(a[3], &ctl);
                    result(compare(*image, r, o, ctl));
                }
            }
            return 0;
        }
        throw Error(L"Unknown command. Use --help.");
    } catch (const Error& e) {
        print(L"ERROR: " + e.wide);
        return 1;
    } catch (const std::exception& e) {
        print(L"ERROR: " + wide(e.what()));
        return 1;
    }
}
} // namespace usb
