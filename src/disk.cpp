#include "common.hpp"
#include <setupapi.h>
#include <devguid.h>
#include <ntddstor.h>
#include <initguid.h>
#include <ntdddisk.h>
#include <diskguid.h>

namespace usb {
static std::wstring prop(HANDLE h, u32 which) {
    std::vector<u8> b(16384);
    STORAGE_PROPERTY_QUERY q{};
    q.PropertyId = StorageDeviceProperty;
    q.QueryType = PropertyStandardQuery;
    DWORD n = 0;
    if (!DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), b.data(), (DWORD)b.size(), &n,
                         nullptr) ||
        n < sizeof(STORAGE_DEVICE_DESCRIPTOR))
        return {};
    auto d = (STORAGE_DEVICE_DESCRIPTOR*)b.data();
    u32 p = which == 0 ? d->VendorIdOffset : which == 1 ? d->ProductIdOffset : d->SerialNumberOffset;
    if (!p || p >= n)
        return {};
    size_t len = 0;
    while (p + len < n && b[p + len])
        ++len;
    std::string s((char*)b.data() + p, len);
    while (!s.empty() && s.back() == ' ')
        s.pop_back();
    try {
        return wide(s);
    } catch (...) {
        return {};
    }
}
std::vector<u32> pathDisks(const std::wstring& path) {
    wchar_t full[32768], root[32768], vol[32768];
    require(GetFullPathNameW(path.c_str(), 32768, full, nullptr) > 0, L"Invalid path");
    require(GetVolumePathNameW(full, root, 32768) != 0, L"Cannot determine volume: " + winerr());
    require(GetVolumeNameForVolumeMountPointW(root, vol, 32768) != 0, L"Cannot identify volume: " + winerr());
    std::wstring v = vol;
    if (v.back() == L'\\')
        v.pop_back();
    Handle h(
        CreateFileW(v.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    require(h.valid(), L"Cannot inspect path volume: " + winerr());
    std::vector<u8> b(65536);
    DWORD n = 0;
    require(DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, b.data(), (DWORD)b.size(),
                            &n, nullptr) != 0,
            L"Cannot inspect path disk: " + winerr());
    require(n >= offsetof(VOLUME_DISK_EXTENTS, Extents), L"Invalid disk extent response");
    auto e = (VOLUME_DISK_EXTENTS*)b.data();
    require(e->NumberOfDiskExtents <= (n - offsetof(VOLUME_DISK_EXTENTS, Extents)) / sizeof(DISK_EXTENT),
            L"Invalid disk extent count");
    std::vector<u32> r;
    for (DWORD i = 0; i < e->NumberOfDiskExtents; i++)
        r.push_back(e->Extents[i].DiskNumber);
    return r;
}
void rejectSameDisk(const std::wstring& file, const Disk& d) {
    auto ids = pathDisks(file);
    require(std::find(ids.begin(), ids.end(), d.number) == ids.end(),
            L"Image file and USB device must be on different physical disks.");
}
void ensureSpace(const std::wstring& file, u64 need) {
    ULARGE_INTEGER a{}, b{}, c{};
    require(GetDiskFreeSpaceExW(parent(file).c_str(), &a, &b, &c) != 0, L"Free space: " + winerr());
    require(need <= a.QuadPart, L"Not enough free space. Required: " + bytes(need));
    wchar_t root[32768], fs[32];
    if (GetVolumePathNameW(file.c_str(), root, 32768) &&
        GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, fs, 32)) {
        if (_wcsicmp(fs, L"FAT32") == 0)
            require(need < 0x100000000ull, L"FAT32 cannot store files of 4 GB or larger.");
    }
}
std::wstring Disk::identity() const {
    return instance + L"|" + serial + L"|" + std::to_wstring(size) + L"|" + std::to_wstring(logical);
}
std::wstring Disk::caption(bool ru) const {
    return (letters.empty() ? L"USB" : letters) + L"  " + vendor + L" " + model + L"  " + bytes(size, ru) +
           L"  [" + std::to_wstring(number) + L"]";
}
static std::wstring regText(HKEY key, const wchar_t* sub, const wchar_t* name) {
    wchar_t b[4096];
    DWORD n = sizeof(b), type = 0;
    if (RegGetValueW(key, sub, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, &type, b, &n) != ERROR_SUCCESS)
        return {};
    return b;
}
std::vector<Disk> disks() {
    std::set<u32> system;
    bool known = false;
    wchar_t win[32768];
    if (GetSystemWindowsDirectoryW(win, 32768)) {
        try {
            auto s = pathDisks(win);
            system.insert(s.begin(), s.end());
            known = !s.empty();
        } catch (...) {
        }
    }
    auto systemPartition = regText(HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup", L"SystemPartition");
    bool bootKnown = false;
    struct Vol {
        std::wstring path, letter, label, fs;
        std::vector<DISK_EXTENT> ext;
        u64 free = 0;
        bool system = false;
    };
    std::vector<Vol> vols;
    wchar_t vname[1024];
    Handle unused;
    HANDLE find = FindFirstVolumeW(vname, 1024);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            Vol v;
            v.path = vname;
            std::wstring op = v.path;
            if (!op.empty() && op.back() == L'\\')
                op.pop_back();
            Handle h(CreateFileW(op.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                                 nullptr));
            if (!h.valid())
                continue;
            std::vector<u8> b(65536);
            DWORD n = 0;
            if (!DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, b.data(),
                                 (DWORD)b.size(), &n, nullptr) ||
                n < offsetof(VOLUME_DISK_EXTENTS, Extents))
                continue;
            auto e = (VOLUME_DISK_EXTENTS*)b.data();
            if (e->NumberOfDiskExtents > (n - offsetof(VOLUME_DISK_EXTENTS, Extents)) / sizeof(DISK_EXTENT))
                continue;
            v.ext.assign(e->Extents, e->Extents + e->NumberOfDiskExtents);
            wchar_t paths[32768];
            DWORD needed = 0;
            if (GetVolumePathNamesForVolumeNameW(v.path.c_str(), paths, 32768, &needed))
                for (wchar_t* p = paths; *p; p += wcslen(p) + 1) {
                    if (!v.letter.empty())
                        v.letter += L" ";
                    v.letter += p;
                }
            wchar_t label[256]{}, fs[64]{};
            GetVolumeInformationW(v.path.c_str(), label, 256, nullptr, nullptr, nullptr, fs, 64);
            v.label = label;
            v.fs = fs;
            ULARGE_INTEGER a{}, bb{}, c{};
            if (GetDiskFreeSpaceExW(v.path.c_str(), &a, &bb, &c))
                v.free = c.QuadPart;
            wchar_t target[4096];
            auto query = op.substr(4);
            if (!systemPartition.empty() && QueryDosDeviceW(query.c_str(), target, 4096) &&
                _wcsicmp(systemPartition.c_str(), target) == 0) {
                v.system = true;
                bootKnown = true;
                for (auto& x : v.ext)
                    system.insert(x.DiskNumber);
            }
            vols.push_back(v);
        } while (FindNextVolumeW(find, vname, 1024));
        FindVolumeClose(find);
    }
    std::vector<Disk> out;
    HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_DISK, nullptr, nullptr,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE)
        return out;
    for (DWORD i = 0;; i++) {
        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize = sizeof(iface);
        if (!SetupDiEnumDeviceInterfaces(set, nullptr, &GUID_DEVINTERFACE_DISK, i, &iface))
            break;
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &need, nullptr);
        if (!need)
            continue;
        std::vector<u8> b(need);
        auto detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)b.data();
        detail->cbSize = sizeof(*detail);
        SP_DEVINFO_DATA dev{};
        dev.cbSize = sizeof(dev);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, need, nullptr, &dev))
            continue;
        Disk d;
        d.interfacePath = detail->DevicePath;
        Handle h(CreateFileW(d.interfacePath.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_EXISTING, 0, nullptr));
        if (!h.valid())
            continue;
        DWORD n = 0;
        STORAGE_DEVICE_NUMBER num{};
        if (!DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &num, sizeof(num), &n, nullptr))
            continue;
        d.number = num.DeviceNumber;
        d.path = L"\\\\.\\PhysicalDrive" + std::to_wstring(d.number);
        wchar_t id[4096];
        if (SetupDiGetDeviceInstanceIdW(set, &dev, id, 4096, nullptr))
            d.instance = id;
        d.vendor = prop(h, 0);
        d.model = prop(h, 1);
        d.serial = prop(h, 2);
        STORAGE_PROPERTY_QUERY q{};
        q.PropertyId = StorageDeviceProperty;
        std::vector<u8> p(16384);
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), p.data(), (DWORD)p.size(), &n,
                            nullptr) &&
            n >= sizeof(STORAGE_DEVICE_DESCRIPTOR))
            d.usb = ((STORAGE_DEVICE_DESCRIPTOR*)p.data())->BusType == BusTypeUsb;
        if (!d.usb)
            continue;
        GET_LENGTH_INFORMATION len{};
        if (DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &len, sizeof(len), &n, nullptr))
            d.size = len.Length.QuadPart;
        DISK_GEOMETRY_EX geom{};
        if (DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, &geom, sizeof(geom), &n,
                            nullptr)) {
            d.logical = geom.Geometry.BytesPerSector;
            if (!d.size)
                d.size = geom.DiskSize.QuadPart;
        }
        q.PropertyId = StorageAccessAlignmentProperty;
        STORAGE_ACCESS_ALIGNMENT_DESCRIPTOR al{};
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), &al, sizeof(al), &n, nullptr)) {
            if (al.BytesPerLogicalSector)
                d.logical = al.BytesPerLogicalSector;
            d.physical = al.BytesPerPhysicalSector;
        }
        GET_DISK_ATTRIBUTES attrs{};
        if (DeviceIoControl(h, IOCTL_DISK_GET_DISK_ATTRIBUTES, nullptr, 0, &attrs, sizeof(attrs), &n,
                            nullptr))
            d.readOnly = (attrs.Attributes & DISK_ATTRIBUTE_READ_ONLY) != 0;
        std::vector<u8> lay(1024 * 1024);
        if (DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, nullptr, 0, lay.data(), (DWORD)lay.size(), &n,
                            nullptr) &&
            n >= offsetof(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry)) {
            auto l = (DRIVE_LAYOUT_INFORMATION_EX*)lay.data();
            d.table = l->PartitionStyle == PARTITION_STYLE_GPT   ? L"GPT"
                      : l->PartitionStyle == PARTITION_STYLE_MBR ? L"MBR"
                                                                 : L"RAW";
            u32 max = (n - (u32)offsetof(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry)) /
                      sizeof(PARTITION_INFORMATION_EX);
            for (u32 j = 0; j < std::min<u32>(l->PartitionCount, max); j++) {
                auto& x = l->PartitionEntry[j];
                if (x.PartitionLength.QuadPart <= 0)
                    continue;
                Partition p2;
                p2.number = x.PartitionNumber;
                p2.offset = x.StartingOffset.QuadPart;
                p2.length = x.PartitionLength.QuadPart;
                p2.boot = x.PartitionStyle == PARTITION_STYLE_MBR && x.Mbr.BootIndicator;
                p2.efi = x.PartitionStyle == PARTITION_STYLE_GPT &&
                         IsEqualGUID(x.Gpt.PartitionType, PARTITION_SYSTEM_GUID);
                p2.type = p2.efi ? L"EFI" : L"Data";
                d.parts.push_back(p2);
            }
        }
        for (auto& v : vols)
            for (auto& x : v.ext)
                if (x.DiskNumber == d.number) {
                    if (!v.letter.empty()) {
                        if (!d.letters.empty())
                            d.letters += L" ";
                        d.letters += v.letter;
                    }
                    for (auto& p2 : d.parts)
                        if (p2.offset == (u64)x.StartingOffset.QuadPart) {
                            p2.volume = v.path;
                            p2.letter = v.letter;
                            p2.label = v.label;
                            p2.fs = v.fs;
                            p2.free = v.free;
                        }
                    if (d.parts.empty()) {
                        Partition p2;
                        p2.number = 1;
                        p2.offset = x.StartingOffset.QuadPart;
                        p2.length = x.ExtentLength.QuadPart;
                        p2.volume = v.path;
                        p2.letter = v.letter;
                        p2.label = v.label;
                        p2.fs = v.fs;
                        p2.free = v.free;
                        d.parts.push_back(p2);
                    }
                }
        d.protectionKnown = known && bootKnown;
        d.protectedDisk = !d.protectionKnown || system.count(d.number) > 0;
        for (auto& p2 : d.parts)
            if (lower(p2.label) == L"vtoyefi" || lower(p2.label) == L"ventoy")
                d.ventoy = true;
        if (d.size && d.logical >= 512 && d.logical <= 65536)
            out.push_back(d);
    }
    SetupDiDestroyDeviceInfoList(set);
    return out;
}
Disk revalidate(const Disk& d, bool forWrite) {
    for (auto& now : disks())
        if (now.interfacePath == d.interfacePath) {
            require(now.identity() == d.identity() && now.number == d.number,
                    L"USB identity changed. Refresh and select the device again.");
            require(now.usb && !now.protectedDisk && now.protectionKnown,
                    L"System disk or device safety cannot be established.");
            if (forWrite)
                require(!now.readOnly, L"Device is write protected");
            return now;
        }
    throw Error(L"USB device disconnected");
}
VolumeLocks::VolumeLocks(const Disk& d, bool dismount) {
    // Enumerate all mounted and unlettered volumes again; never rely only on drive letters.
    wchar_t vname[1024];
    HANDLE find = FindFirstVolumeW(vname, 1024);
    require(find != INVALID_HANDLE_VALUE, L"Cannot enumerate volumes before locking");
    try {
        do {
            std::wstring path = vname;
            if (path.back() == L'\\')
                path.pop_back();
            Handle probe(CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                     OPEN_EXISTING, 0, nullptr));
            if (!probe.valid())
                continue;
            std::vector<u8> b(65536);
            DWORD n = 0;
            if (!DeviceIoControl(probe, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, b.data(),
                                 (DWORD)b.size(), &n, nullptr) ||
                n < offsetof(VOLUME_DISK_EXTENTS, Extents))
                continue;
            auto e = (VOLUME_DISK_EXTENTS*)b.data();
            require(e->NumberOfDiskExtents <=
                        (n - offsetof(VOLUME_DISK_EXTENTS, Extents)) / sizeof(DISK_EXTENT),
                    L"Invalid volume mapping");
            bool belongs = false;
            for (u32 i = 0; i < e->NumberOfDiskExtents; i++)
                if (e->Extents[i].DiskNumber == d.number)
                    belongs = true;
            if (!belongs)
                continue;
            require(e->NumberOfDiskExtents == 1, L"Spanned volumes are unsupported");
            probe = Handle();
            Handle lock(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
            require(lock.valid(), L"Cannot open volume for exclusive lock: " + winerr());
            require(DeviceIoControl(lock, FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0, &n, nullptr) != 0,
                    L"Cannot lock USB volume. Close Explorer and programs using this device. " + winerr());
            if (dismount)
                require(DeviceIoControl(lock, FSCTL_DISMOUNT_VOLUME, nullptr, 0, nullptr, 0, &n, nullptr) !=
                            0,
                        L"Cannot dismount volume: " + winerr());
            handles_.push_back(std::move(lock));
        } while (FindNextVolumeW(find, vname, 1024));
    } catch (...) {
        FindVolumeClose(find);
        throw;
    }
    FindVolumeClose(find);
}
} // namespace usb
