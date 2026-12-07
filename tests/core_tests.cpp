#include "../src/common.hpp"
#include <iostream>
#include <cstring>

using namespace usb;
struct PatternReader : Reader {
    u64 length = 32 * 1024 * 1024;
    bool fail = false, delay = false;
    u64 failStart = 2 * 1024 * 1024;
    u32 failLength = 1024;
    u64 size() const override {
        return length;
    }
    void read(u64 off, void* p, u32 n) override {
        require(off <= length && n <= length - off, L"Bounds");
        if (delay)
            Sleep(2);
        if (fail && off < failStart + failLength && off + n > failStart)
            throw Error(L"Simulated media error");
        for (u32 i = 0; i < n; i++)
            ((u8*)p)[i] = u8(((off + i) / 512) * 17 + 23);
    }
};
int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, L"Output directory required");
        std::wstring root = argv[1];
        CreateDirectoryW(root.c_str(), nullptr);
        std::wstring dir = root + L"\\run-" + std::to_wstring(GetTickCount64()) + L"-" +
                           std::to_wstring(GetCurrentProcessId());
        CreateDirectoryW(dir.c_str(), nullptr);
        std::wstring report;
        int count = 0;
        auto pass = [&](const std::wstring& s) {
            report += s + L" PASS\r\n";
            count++;
        };
        PatternReader source;
        Options o;
        o.buffer = 65536;
        Control cancel;
        source.delay = true;
        cancel.onProgress = [&](const Progress& p) {
            if (p.stage == L"Create image" && p.done >= 65536)
                cancel.cancel = true;
        };
        bool interrupted = false;
        auto path = dir + L"\\resume.img";
        try {
            backup(source, path, o, cancel, false, false, L"test-device");
        } catch (const Error& e) {
            interrupted = e.wide == L"CANCELLED";
        }
        require(interrupted, L"Cancellation not observed");
        require(GetFileAttributesW((path + L".resume").c_str()) != INVALID_FILE_ATTRIBUTES,
                L"No durable checkpoint");
        pass(L"cancel-checkpoint");
        source.delay = false;
        Control resumed;
        auto result = backup(source, path, o, resumed, false, true, L"test-device");
        RawReader restored(path);
        Control cmp;
        compare(source, restored, o, cmp);
        pass(L"resume-content-and-identity");
        auto wrong = dir + L"\\wrong.img";
        Control cancel2;
        cancel2.onProgress = [&](const Progress& p) {
            if (p.stage == L"Create image")
                cancel2.cancel = true;
        };
        try {
            backup(source, wrong, o, cancel2, false, false, L"device-A");
        } catch (const Error&) {
        }
        bool rejected = false;
        Control c3;
        try {
            backup(source, wrong, o, c3, false, true, L"device-B");
        } catch (const Error&) {
            rejected = true;
        }
        require(rejected, L"Wrong identity accepted");
        pass(L"resume-wrong-identity-refused");
        {
            File corrupt(wrong + L".partial", true);
            u8 value = 0;
            corrupt.write(10, &value, 1);
        }
        rejected = false;
        Control c4;
        try {
            backup(source, wrong, o, c4, false, true, L"device-A");
        } catch (const Error&) {
            rejected = true;
        }
        require(rejected, L"Changed prefix accepted");
        pass(L"resume-corrupt-prefix-refused");
        PatternReader damaged;
        damaged.fail = true;
        damaged.length = 4 * 1024 * 1024;
        o.rescue = true;
        o.retries = 0;
        Control rescue;
        auto rescuePath = dir + L"\\rescue.img";
        result = backup(damaged, rescuePath, o, rescue);
        require(result.bad == 1024 && rescue.errors == 2, L"Unreadable sectors not reported correctly");
        {
            File f(rescuePath);
            std::vector<u8> b(1024, 1);
            f.read(damaged.failStart, b.data(), 1024);
            for (auto c : b)
                require(c == 0, L"Unreadable sectors not zero filled");
        }
        pass(L"rescue-zero-fill-and-bad-map");
        Control damagedVerify;
        require(verifyImage(rescuePath, o, damagedVerify).bad == 1024,
                L"RAW damage map was not recognised during verification");
        o.gentle = true;
        Control gentle;
        result = backup(damaged, dir + L"\\gentle.img", o, gentle);
        require(result.bad == 1024, L"Two-pass rescue mismatch");
        pass(L"two-pass-rescue");
        o.gentle = false;
        Control sbu;
        result = backup(damaged, dir + L"\\damaged.sbu", o, sbu);
        auto r = openImage(dir + L"\\damaged.sbu");
        require(r->badBytes() == 1024, L"SBU bad-byte metadata lost");
        pass(L"sbu-incomplete-metadata");
        {
            File huge(dir + L"\\large-sparse.img", true, true);
            DWORD n = 0;
            require(DeviceIoControl(huge.handle(), FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &n, nullptr) !=
                        0,
                    L"Sparse files not available");
            u64 length = 3ull * 1024 * 1024 * 1024 * 1024 + 65536;
            huge.resize(length);
            std::vector<u8> b(4096, 0x6a), check(4096);
            huge.write(length - 4096, b.data(), 4096);
            huge.read(length - 4096, check.data(), 4096);
            require(check == b, L"64-bit file offset failed");
            bool bounds = false;
            try {
                huge.read(length, b.data(), 512);
            } catch (const Error&) {
                bounds = true;
            }
            require(bounds, L"Read boundary not enforced");
        }
        pass(L"offsets-above-2TB-and-bounds");
        bool overflow = false;
        try {
            add(UINT64_MAX, 1);
        } catch (const Error&) {
            overflow = true;
        }
        require(overflow, L"Overflow not rejected");
        pass(L"integer-overflow-check");
        // Pausing and cancellation must remain responsive without holding the GUI thread.
        Control pause;
        pause.pause = true;
        std::atomic<bool> caught{false};
        std::thread t([&]() {
            try {
                pause.checkpoint();
            } catch (const Error&) {
                caught = true;
            }
        });
        Sleep(100);
        pause.cancel = true;
        t.join();
        require(caught, L"Paused operation did not cancel");
        pass(L"cancel-while-paused");
        saveText(root + L"\\core-results.txt", report + L"Tests: " + std::to_wstring(count) + L"\r\n");
        std::cout << "Core tests passed: " << count << "\n";
        return 0;
    } catch (const Error& e) {
        std::cout << utf8(e.wide) << "\n";
        return 1;
    } catch (const std::exception& e) {
        std::cout << e.what() << "\n";
        return 1;
    }
}
