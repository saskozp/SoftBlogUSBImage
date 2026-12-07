#include "common.hpp"
#include <imapi2fs.h>
#include <shlwapi.h>
#include <comdef.h>

namespace usb {
template <class T> struct Com {
    T* p = nullptr;
    ~Com() {
        if (p)
            p->Release();
    }
    T** out() {
        return &p;
    }
    T* operator->() {
        return p;
    }
};
static void hr(HRESULT h, const wchar_t* s) {
    if (FAILED(h)) {
        _com_error e(h);
        throw Error(std::wstring(s) + L": " + e.ErrorMessage() + L" (HRESULT " + std::to_wstring((u32)h) +
                    L")");
    }
}
static void rejectReparse(const std::wstring& path, Control& ctl, u32 depth = 0) {
    ctl.checkpoint();
    require(depth < 128, L"ISO folder depth exceeds limit");
    DWORD a = GetFileAttributesW(path.c_str());
    require(a != INVALID_FILE_ATTRIBUTES, L"Cannot read ISO source: " + path);
    require(!(a & FILE_ATTRIBUTE_REPARSE_POINT), L"ISO source contains a link/reparse point: " + path);
    if (!(a & FILE_ATTRIBUTE_DIRECTORY))
        return;
    WIN32_FIND_DATAW f{};
    HANDLE search = FindFirstFileW((path + L"\\*").c_str(), &f);
    if (search == INVALID_HANDLE_VALUE) {
        require(GetLastError() == ERROR_FILE_NOT_FOUND, L"Cannot enumerate ISO folder: " + winerr());
        return;
    }
    try {
        do {
            if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L".."))
                continue;
            rejectReparse(path + L"\\" + f.cFileName, ctl, depth + 1);
        } while (FindNextFileW(search, &f));
    } catch (...) {
        FindClose(search);
        throw;
    }
    FindClose(search);
}
void createIso(const std::vector<std::wstring>& paths, const std::wstring& output, const std::wstring& label,
               int systems, const std::wstring& boot, Control& ctl) {
    require(!paths.empty(), L"No ISO files selected");
    require(systems > 0 && systems <= 7, L"Invalid ISO filesystems");
    for (auto& p : paths)
        rejectReparse(p, ctl);
    HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    require(SUCCEEDED(init), L"COM init failed");
    struct End {
        ~End() {
            CoUninitialize();
        }
    } end;
    CLSID cls{};
    hr(CLSIDFromProgID(L"IMAPI2FS.MsftFileSystemImage", &cls), L"IMAPI file image component");
    Com<IFileSystemImage> image;
    hr(CoCreateInstance(cls, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IFileSystemImage), (void**)image.out()),
       L"Create IMAPI image");
    hr(image->put_FileSystemsToCreate((FsiFileSystems)systems), L"Set ISO/Joliet/UDF");
    hr(image->put_FreeMediaBlocks(0x7fffffff), L"Set maximum image size");
    BSTR name = SysAllocString(label.c_str());
    HRESULT res = image->put_VolumeName(name);
    SysFreeString(name);
    hr(res, L"Set volume label");
    Com<IFsiDirectoryItem> root;
    hr(image->get_Root(root.out()), L"ISO root");
    for (size_t i = 0; i < paths.size(); i++) {
        ctl.report(i, paths.size(), 0, L"Add ISO files", true);
        BSTR path = SysAllocString(paths[i].c_str());
        HRESULT h;
        if (GetFileAttributesW(paths[i].c_str()) & FILE_ATTRIBUTE_DIRECTORY)
            h = root->AddTree(path, paths.size() == 1 ? VARIANT_FALSE : VARIANT_TRUE);
        else {
            Com<IStream> stream;
            h = SHCreateStreamOnFileEx(path, STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr,
                                       stream.out());
            if (SUCCEEDED(h)) {
                BSTR n = SysAllocString(filename(paths[i]).c_str());
                h = root->AddFile(n, stream.p);
                SysFreeString(n);
            }
        }
        SysFreeString(path);
        hr(h, L"Add ISO item");
    }
    Com<IBootOptions> options;
    Com<IStream> bootStream;
    if (!boot.empty()) {
        hr(CLSIDFromProgID(L"IMAPI2FS.BootOptions", &cls), L"BootOptions component");
        hr(CoCreateInstance(cls, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IBootOptions),
                            (void**)options.out()),
           L"Create boot options");
        hr(SHCreateStreamOnFileEx(boot.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr,
                                  bootStream.out()),
           L"Open El Torito boot image");
        hr(options->put_Emulation(EmulationNone), L"Set boot emulation");
        hr(options->AssignBootImage(bootStream.p), L"Assign El Torito image");
        hr(image->put_BootImageOptions(options.p), L"Set boot image");
    }
    ctl.report(0, 0, 0, L"Build ISO filesystem (IMAPI)", true);
    Com<IFileSystemImageResult> result;
    hr(image->CreateResultImage(result.out()), L"Build ISO");
    Com<IStream> stream;
    hr(result->get_ImageStream(stream.out()), L"ISO image stream");
    STATSTG st{};
    hr(stream->Stat(&st, STATFLAG_NONAME), L"ISO stream size");
    ensureSpace(output, st.cbSize.QuadPart);
    require(GetFileAttributesW(output.c_str()) == INVALID_FILE_ATTRIBUTES, L"Output already exists");
    std::wstring partial = output + L".partial";
    {
        File out(partial, true, true);
        std::vector<u8> b(4 * 1024 * 1024);
        u64 done = 0;
        while (done < st.cbSize.QuadPart) {
            ctl.checkpoint();
            ULONG got = 0, n = (ULONG)std::min<u64>(b.size(), st.cbSize.QuadPart - done);
            hr(stream->Read(b.data(), n, &got), L"Read ISO stream");
            require(got == n, L"Truncated ISO stream");
            out.write(done, b.data(), got);
            done += got;
            ctl.report(done, st.cbSize.QuadPart, done, L"Write ISO image");
        }
        out.flush();
    }
    require(MoveFileExW(partial.c_str(), output.c_str(), MOVEFILE_WRITE_THROUGH) != 0,
            L"Cannot commit ISO image");
    Options o;
    auto check = verifyImage(output, o, ctl);
    saveText(output + L".sha256", check.digest + L"  " + filename(output) + L"\r\n");
}
} // namespace usb
