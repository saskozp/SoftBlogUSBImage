#include "common.hpp"
#include <shellapi.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <dbt.h>
#include <cstring>

using namespace usb;
namespace {
HINSTANCE inst;
HWND mainWnd = nullptr;
HFONT font = nullptr, bold = nullptr, titleFont = nullptr;
HBRUSH bgBrush = nullptr, panelBrush = nullptr;
int dpi = 96, page = 0, formatIndex = 0, scopeIndex = 0, scrollY = 0, contentHeight = 860;
bool dark = false, building = false, busy = false, closing = false;
bool renderPending = false, testFileDialogs = false;
int testDialogsOpened = 0;
std::wstring testDialogName, testDialogDirectory, testDispatchError;
std::wstring selectedIdentity, lastStatus;
std::map<std::wstring, std::wstring> locale;
std::vector<HWND> children;
std::shared_ptr<Reader> pendingReader;
ImageInfo pendingInfo;
std::map<int, bool> formFlags;
std::vector<Disk> devices;
std::unique_ptr<Control> control;
std::thread worker;
std::vector<std::wstring> isoPaths;
std::wstring isoLabel = L"SOFTBLOG", isoBoot;
int isoSystems = 7;
COLORREF bg, panel, fg, muted, edge, accent, accentText;
const UINT PROGRESS_MSG = WM_APP + 1, DONE_MSG = WM_APP + 2, RENDER_MSG = WM_APP + 3;
enum {
    NAV = 100,
    SOURCE = 200,
    SCOPE,
    TARGET,
    PATH,
    BROWSE,
    FORMAT,
    LEVEL,
    RESCUE,
    GENTLE,
    RESUME,
    COMPACT,
    COMPARE,
    START,
    PAUSE,
    CANCEL,
    REFRESH,
    ADMIN,
    INFO,
    MAP,
    STATUS,
    PROGRESS,
    ISO_OPTIONS,
    DEVICE_DETAILS,
    LANG = 300,
    THEME,
    BUFFER,
    RETRIES,
    HASH,
    VERIFY,
    SOUND,
    SLEEP,
    LOGGING,
    DEFAULT_DIR,
    DEFAULT_DIR_BROWSE,
    DEFAULT_FORMAT,
    DEFAULTS,
    LOG_VIEW,
    LOG_EXPORT,
    LOG_CLEAR,
    WEBSITE,
    GITHUB,
    HELP
};
struct Config {
    std::wstring lang, dir, hash = L"SHA256", path;
    int theme = 0, buffer = 4, retries = 2, level = 2, format = 0, width = 1140, height = 900,
        x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    bool verify = true, sound = true, sleep = true, log = true;
};
Config config;
int sc(int n) {
    return MulDiv(n, dpi, 96);
}
int unsc(int n) {
    return MulDiv(n, 96, dpi);
}
std::wstring tr(const std::wstring& key) {
    auto it = locale.find(key);
    return it == locale.end() ? key : it->second;
}
bool ru() {
    return config.lang == L"ru";
}
std::wstring uiTestDir;
std::wstring text(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s(n + 1, 0);
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(n);
    return s;
}
std::wstring field(int id) {
    return text(GetDlgItem(mainWnd, id));
}
int selection(int id) {
    return (int)SendDlgItemMessageW(mainWnd, id, CB_GETCURSEL, 0, 0);
}
bool checked(int id) {
    auto h = GetDlgItem(mainWnd, id);
    if (GetPropW(h, L"CheckControl"))
        return GetPropW(h, L"Checked") != nullptr;
    return SendDlgItemMessageW(mainWnd, id, BM_GETCHECK, 0, 0) == BST_CHECKED;
}
void check(int id, bool v) {
    auto h = GetDlgItem(mainWnd, id);
    if (GetPropW(h, L"CheckControl")) {
        SetPropW(h, L"Checked", (HANDLE)(INT_PTR)(v ? 1 : 0));
        InvalidateRect(h, nullptr, TRUE);
        return;
    }
    SendDlgItemMessageW(mainWnd, id, BM_SETCHECK, v ? BST_CHECKED : BST_UNCHECKED, 0);
}
void loadLocale() {
    locale.clear();
    try {
        std::wistringstream in(readText(exeDir() + L"locales\\" + config.lang + L".ini"));
        std::wstring line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == L'\r')
                line.pop_back();
            auto pos = line.find(L'=');
            if (pos == line.npos || line.empty() || line[0] == L'#')
                continue;
            auto val = line.substr(pos + 1);
            size_t at = 0;
            while ((at = val.find(L"\\n", at)) != val.npos) {
                val.replace(at, 2, L"\r\n");
                at += 2;
            }
            locale[line.substr(0, pos)] = val;
        }
    } catch (const Error& e) {
        MessageBoxW(nullptr, e.wide.c_str(), L"Language file missing", MB_ICONERROR);
    }
}
int iniInt(const wchar_t* k, int def) {
    return GetPrivateProfileIntW(L"Settings", k, def, config.path.c_str());
}
std::wstring iniText(const wchar_t* k, const wchar_t* def) {
    wchar_t b[32768];
    GetPrivateProfileStringW(L"Settings", k, def, b, 32768, config.path.c_str());
    return b;
}
void loadConfig() {
    config.path = exeDir() + L"SoftBlogUSBImage.ini";
    auto probe = exeDir() + L"write-test-" + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE f =
        CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        CloseHandle(f);
        DeleteFileW(probe.c_str());
    } else {
        wchar_t data[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, nullptr, 0, data))) {
            auto dir = std::wstring(data) + L"\\SoftBlogUSBImage";
            CreateDirectoryW(dir.c_str(), nullptr);
            config.path = dir + L"\\SoftBlogUSBImage.ini";
        }
    }
    auto systemLang = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN ? L"ru" : L"en";
    config.lang = iniText(L"Language", systemLang);
    if (config.lang != L"ru" && config.lang != L"en")
        config.lang = systemLang;
    config.dir = iniText(L"ImageFolder", exeDir().c_str());
    config.theme = std::clamp(iniInt(L"Theme", 0), 0, 2);
    config.buffer = iniInt(L"BufferMB", 4);
    if (config.buffer != 1 && config.buffer != 4 && config.buffer != 8 && config.buffer != 16)
        config.buffer = 4;
    config.retries = std::clamp(iniInt(L"Retries", 2), 0, 10);
    config.level = std::clamp(iniInt(L"Compression", 2), 0, 3);
    config.format = std::clamp(iniInt(L"Format", 0), 0, 5);
    formatIndex = config.format;
    config.hash = iniText(L"Hash", L"SHA256");
    if (config.hash != L"SHA256" && config.hash != L"SHA512" && config.hash != L"SHA1" &&
        config.hash != L"MD5")
        config.hash = L"SHA256";
    config.verify = iniInt(L"Verify", 1) != 0;
    config.sound = iniInt(L"Sound", 1) != 0;
    config.sleep = iniInt(L"PreventSleep", 1) != 0;
    config.log = iniInt(L"Log", 1) != 0;
    config.width = std::clamp(iniInt(L"Width", 1140), 1000, 2200);
    config.height = std::clamp(iniInt(L"Height", 900), 860, 1600);
    config.x = iniInt(L"X", CW_USEDEFAULT);
    config.y = iniInt(L"Y", CW_USEDEFAULT);
}
void saveConfig() {
    if (!uiTestDir.empty())
        return;
    auto write = [&](const wchar_t* k, const std::wstring& v) {
        WritePrivateProfileStringW(L"Settings", k, v.c_str(), config.path.c_str());
    };
    auto number = [&](const wchar_t* k, int n) { write(k, std::to_wstring(n)); };
    write(L"Language", config.lang);
    write(L"ImageFolder", config.dir);
    write(L"Hash", config.hash);
    number(L"Theme", config.theme);
    number(L"BufferMB", config.buffer);
    number(L"Retries", config.retries);
    number(L"Compression", config.level);
    number(L"Format", config.format);
    number(L"Verify", config.verify);
    number(L"Sound", config.sound);
    number(L"PreventSleep", config.sleep);
    number(L"Log", config.log);
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (mainWnd && GetWindowPlacement(mainWnd, &wp)) {
        number(L"Width", unsc(wp.rcNormalPosition.right - wp.rcNormalPosition.left));
        number(L"Height", unsc(wp.rcNormalPosition.bottom - wp.rcNormalPosition.top));
        number(L"X", wp.rcNormalPosition.left);
        number(L"Y", wp.rcNormalPosition.top);
    }
}
void palette() {
    DWORD light = 1, n = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &n);
    dark = config.theme == 2 || (config.theme == 0 && !light);
    bg = dark ? RGB(18, 25, 36) : RGB(243, 246, 250);
    panel = dark ? RGB(28, 38, 53) : RGB(255, 255, 255);
    fg = dark ? RGB(232, 239, 247) : RGB(24, 43, 65);
    muted = dark ? RGB(165, 182, 204) : RGB(90, 110, 132);
    edge = dark ? RGB(58, 74, 96) : RGB(211, 222, 234);
    accent = dark ? RGB(94, 224, 195) : RGB(0, 117, 105);
    accentText = dark ? RGB(12, 40, 38) : RGB(255, 255, 255);
    if (bgBrush)
        DeleteObject(bgBrush);
    if (panelBrush)
        DeleteObject(panelBrush);
    bgBrush = CreateSolidBrush(bg);
    panelBrush = CreateSolidBrush(panel);
    if (mainWnd) {
        auto lib = LoadLibraryW(L"dwmapi.dll");
        if (lib) {
            using Fn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
            auto fn = (Fn)GetProcAddress(lib, "DwmSetWindowAttribute");
            BOOL value = dark;
            if (fn) {
                fn(mainWnd, 20, &value, sizeof(value));
                fn(mainWnd, 19, &value, sizeof(value));
            }
            FreeLibrary(lib);
        }
    }
}
void fonts() {
    if (font)
        DeleteObject(font);
    if (bold)
        DeleteObject(bold);
    if (titleFont)
        DeleteObject(titleFont);
    font = CreateFontW(-sc(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
                       CLEARTYPE_QUALITY, 0, L"Segoe UI");
    bold = CreateFontW(-sc(14), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
                       CLEARTYPE_QUALITY, 0, L"Segoe UI");
    titleFont = CreateFontW(-sc(24), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
                            CLEARTYPE_QUALITY, 0, L"Segoe UI");
}
HWND add(HWND parent, int id, const wchar_t* cls, const std::wstring& s, int x, int y, int w, int h,
         DWORD style = 0) {
    HWND c = CreateWindowExW((!wcscmp(cls, L"EDIT") || !wcscmp(cls, L"COMBOBOX")) ? WS_EX_CLIENTEDGE : 0, cls,
                             s.c_str(), WS_CHILD | WS_VISIBLE | style, sc(x),
                             sc(y - (parent == mainWnd ? scrollY : 0)), sc(w), sc(h), parent,
                             (HMENU)(INT_PTR)id, inst, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    if (parent == mainWnd)
        children.push_back(c);
    if (!wcscmp(cls, L"EDIT"))
        SendMessageW(c, EM_SETLIMITTEXT, 32760, 0);
    return c;
}
HWND label(int id, const std::wstring& s, int x, int y, int w, int h = 22) {
    return add(mainWnd, id, L"STATIC", s, x, y, w, h, SS_LEFT | SS_NOPREFIX);
}
HWND button(int id, const std::wstring& s, int x, int y, int w, int h = 34, HWND parent = nullptr) {
    return add(parent ? parent : mainWnd, id, L"BUTTON", s, x, y, w, h, BS_OWNERDRAW | WS_TABSTOP);
}
HWND combo(int id, const std::vector<std::wstring>& items, int selected, int x, int y, int w, int h = 250,
           HWND parent = nullptr) {
    HWND c = add(parent ? parent : mainWnd, id, L"COMBOBOX", L"", x, y, w, h,
                 CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP);
    SendMessageW(c, CB_SETITEMHEIGHT, (WPARAM)-1, sc(24));
    SendMessageW(c, CB_SETITEMHEIGHT, 0, sc(24));
    for (auto& s : items)
        SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)s.c_str());
    SendMessageW(c, CB_SETCURSEL, selected, 0);
    return c;
}
HWND tick(int id, const std::wstring& s, int x, int y, int w, bool value) {
    auto c = add(mainWnd, id, L"BUTTON", s, x, y, w, 24, BS_OWNERDRAW | WS_TABSTOP);
    SetPropW(c, L"CheckControl", (HANDLE)1);
    check(id, value);
    return c;
}
LRESULT colours(UINT m, WPARAM wp, LPARAM) {
    HDC dc = (HDC)wp;
    SetTextColor(dc, fg);
    SetBkColor(dc, (m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX) ? panel : bg);
    return (LRESULT)((m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX) ? panelBrush : bgBrush);
}
void drawButton(DRAWITEMSTRUCT* d) {
    if (d->CtlType == ODT_COMBOBOX) {
        RECT r = d->rcItem;
        bool selected = (d->itemState & ODS_SELECTED) != 0;
        HBRUSH b = CreateSolidBrush(selected ? accent : panel);
        FillRect(d->hDC, &r, b);
        DeleteObject(b);
        int index =
            d->itemID == (UINT)-1 ? (int)SendMessageW(d->hwndItem, CB_GETCURSEL, 0, 0) : (int)d->itemID;
        int n = (int)SendMessageW(d->hwndItem, CB_GETLBTEXTLEN, index, 0);
        if (n >= 0 && n < 32768) {
            std::wstring s(n + 1, 0);
            SendMessageW(d->hwndItem, CB_GETLBTEXT, index, (LPARAM)s.data());
            SetBkMode(d->hDC, TRANSPARENT);
            SetTextColor(d->hDC, selected ? accentText : fg);
            SelectObject(d->hDC, font);
            r.left += sc(8);
            DrawTextW(d->hDC, s.c_str(), n, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        return;
    }
    if (GetPropW(d->hwndItem, L"CheckControl")) {
        FillRect(d->hDC, &d->rcItem, bgBrush);
        RECT box = d->rcItem;
        box.left += sc(1);
        box.top += (box.bottom - box.top - sc(16)) / 2;
        box.right = box.left + sc(16);
        box.bottom = box.top + sc(16);
        bool value = GetPropW(d->hwndItem, L"Checked") != nullptr;
        HBRUSH b = CreateSolidBrush(value ? accent : panel);
        FillRect(d->hDC, &box, b);
        DeleteObject(b);
        FrameRect(d->hDC, &box, (HBRUSH)GetStockObject(GRAY_BRUSH));
        if (value) {
            HPEN pen = CreatePen(PS_SOLID, sc(2), accentText);
            auto old = SelectObject(d->hDC, pen);
            MoveToEx(d->hDC, box.left + sc(3), box.top + sc(8), nullptr);
            LineTo(d->hDC, box.left + sc(7), box.top + sc(12));
            LineTo(d->hDC, box.left + sc(13), box.top + sc(4));
            SelectObject(d->hDC, old);
            DeleteObject(pen);
        }
        RECT r = d->rcItem;
        r.left += sc(24);
        SetBkMode(d->hDC, TRANSPARENT);
        SetTextColor(d->hDC, (d->itemState & ODS_DISABLED) ? muted : fg);
        SelectObject(d->hDC, font);
        auto s = text(d->hwndItem);
        DrawTextW(d->hDC, s.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (d->itemState & ODS_FOCUS)
            DrawFocusRect(d->hDC, &r);
        return;
    }
    bool nav = d->CtlID >= NAV && d->CtlID < NAV + 8, active = nav && (int)d->CtlID == NAV + page,
         primary = d->CtlID == START || d->CtlID == 5001;
    COLORREF fill = (active || primary) ? accent : panel;
    RECT r = d->rcItem;
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, active || primary ? fill : edge);
    auto oldB = SelectObject(d->hDC, b), oldP = SelectObject(d->hDC, p);
    RoundRect(d->hDC, r.left, r.top, r.right, r.bottom, sc(8), sc(8));
    SelectObject(d->hDC, oldB);
    SelectObject(d->hDC, oldP);
    DeleteObject(b);
    DeleteObject(p);
    SetBkMode(d->hDC, TRANSPARENT);
    SetTextColor(d->hDC, (d->itemState & ODS_DISABLED) ? muted : (active || primary) ? accentText : fg);
    auto oldF = SelectObject(d->hDC, active || primary ? bold : font);
    auto s = text(d->hwndItem);
    if (nav)
        r.left += sc(14);
    DrawTextW(d->hDC, s.c_str(), -1, &r,
              DT_SINGLELINE | DT_VCENTER | (nav ? DT_LEFT : DT_CENTER) | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (d->itemState & ODS_FOCUS) {
        InflateRect(&r, -sc(4), -sc(4));
        DrawFocusRect(d->hDC, &r);
    }
    SelectObject(d->hDC, oldF);
}
const wchar_t* navKeys[] = {L"nav_create", L"nav_restore", L"nav_clone",    L"nav_verify",
                            L"nav_browse", L"nav_device",  L"nav_settings", L"nav_about"};
const wchar_t* hintKeys[] = {L"hint_create", L"hint_restore", L"hint_clone",    L"hint_verify",
                             L"hint_browse", L"hint_device",  L"hint_settings", L"hint_about"};
const wchar_t* fmtKeys[] = {L"format_raw", L"format_gz",       L"format_zst",
                            L"format_sbu", L"format_sbu_full", L"format_iso"};
std::vector<std::wstring> formats() {
    std::vector<std::wstring> v;
    for (auto k : fmtKeys)
        v.push_back(tr(k));
    return v;
}
std::vector<std::wstring> levels() {
    return {tr(L"level_none"), tr(L"level_fast"), tr(L"level_optimal"), tr(L"level_max")};
}
Disk* selected() {
    int i = selection(SOURCE);
    return i >= 0 && i < (int)devices.size() ? &devices[i] : nullptr;
}
std::wstring diskDetails(const Disk& d) {
    std::wstring s = d.vendor + L" " + d.model + L"   |   " + tr(L"disk_number") + L" " +
                     std::to_wstring(d.number) + L"   |   " + d.table + L"\r\n" + tr(L"size") + L": " +
                     bytes(d.size, ru()) + L" (" + std::to_wstring(d.size) + L" B)   |   " + tr(L"sectors") +
                     L": " + std::to_wstring(d.logical) + L" / " + std::to_wstring(d.physical) + L" B\r\n" +
                     tr(L"serial") + L": " + (d.serial.empty() ? tr(L"unknown") : d.serial) + L"   |   " +
                     tr(L"write_protected") + L": " + tr(d.readOnly ? L"yes" : L"no");
    if (d.protectedDisk)
        s += L"\r\n" + tr(L"protected");
    if (d.ventoy)
        s += L"\r\n" + tr(L"ventoy");
    return s;
}
std::wstring partitionDetails(const Disk& d) {
    std::wstring all;
    for (const auto& p : d.parts)
        all += L"#" + std::to_wstring(p.number) + L"  " + p.letter + L"  " + p.fs + L"  " + p.label + L"  " +
               bytes(p.length, ru()) + L"  " + tr(L"free") + L": " + bytes(p.free, ru()) + L"  @ " +
               std::to_wstring(p.offset) + L" B" + (p.efi ? L"  EFI" : L"") + (p.boot ? L"  BIOS" : L"") +
               L"\r\n";
    if (d.ventoy)
        all += L"\r\n" + tr(L"ventoy_note");
    return all;
}
void updateDisk() {
    auto d = selected();
    if (d)
        selectedIdentity = d->identity();
    SendDlgItemMessageW(mainWnd, SCOPE, CB_RESETCONTENT, 0, 0);
    SendDlgItemMessageW(mainWnd, SCOPE, CB_ADDSTRING, 0, (LPARAM)tr(L"whole_disk").c_str());
    if (d && page != 2)
        for (auto& p : d->parts) {
            auto s = tr(L"partition") + L" " + std::to_wstring(p.number) + L"  " + p.letter + L"  " + p.fs +
                     L"  " + bytes(p.length, ru());
            SendDlgItemMessageW(mainWnd, SCOPE, CB_ADDSTRING, 0, (LPARAM)s.c_str());
        }
    if (!d || scopeIndex > (int)d->parts.size())
        scopeIndex = 0;
    if (page == 2)
        scopeIndex = 0;
    SendDlgItemMessageW(mainWnd, SCOPE, CB_SETCURSEL, scopeIndex, 0);
    SetDlgItemTextW(mainWnd, INFO, d ? diskDetails(*d).c_str() : tr(L"no_usb").c_str());
    SetDlgItemTextW(mainWnd, DEVICE_DETAILS, d ? partitionDetails(*d).c_str() : tr(L"no_usb").c_str());
    InvalidateRect(GetDlgItem(mainWnd, MAP), nullptr, TRUE);
}
void populateDisks(bool refresh) {
    if (refresh)
        devices = disks();
    std::vector<std::wstring> items;
    int chosen = 0;
    for (size_t i = 0; i < devices.size(); i++) {
        items.push_back(devices[i].caption(ru()));
        if (devices[i].identity() == selectedIdentity)
            chosen = (int)i;
    }
    auto set = [&](int id, int which) {
        SendDlgItemMessageW(mainWnd, id, CB_RESETCONTENT, 0, 0);
        if (items.empty())
            SendDlgItemMessageW(mainWnd, id, CB_ADDSTRING, 0, (LPARAM)tr(L"no_usb").c_str());
        else
            for (auto& s : items)
                SendDlgItemMessageW(mainWnd, id, CB_ADDSTRING, 0, (LPARAM)s.c_str());
        SendDlgItemMessageW(mainWnd, id, CB_SETCURSEL, which, 0);
    };
    set(SOURCE, chosen);
    set(TARGET, devices.size() > 1 ? (chosen == 0 ? 1 : 0) : 0);
    updateDisk();
}
void drawMap(DRAWITEMSTRUCT* d) {
    FillRect(d->hDC, &d->rcItem, panelBrush);
    auto disk = selected();
    if (!disk || !disk->size)
        return;
    int width = d->rcItem.right - d->rcItem.left;
    auto parts = disk->parts;
    std::sort(parts.begin(), parts.end(), [](auto& a, auto& b) { return a.offset < b.offset; });
    u64 last = 0;
    int index = 0;
    auto segment = [&](u64 start, u64 length, bool gap, const std::wstring& name) {
        if (!length)
            return;
        RECT r = d->rcItem;
        r.left += (int)((long double)start / disk->size * width);
        r.right = d->rcItem.left + (int)((long double)(start + length) / disk->size * width);
        if (r.right <= r.left)
            r.right = r.left + 1;
        COLORREF c = gap ? (dark ? RGB(64, 78, 97) : RGB(216, 225, 236))
                         : (index++ % 2 ? RGB(58, 128, 169) : RGB(0, 139, 124));
        HBRUSH b = CreateSolidBrush(c);
        FillRect(d->hDC, &r, b);
        DeleteObject(b);
        if (r.right - r.left > sc(65)) {
            SetBkMode(d->hDC, TRANSPARENT);
            SetTextColor(d->hDC, gap ? fg : RGB(255, 255, 255));
            r.left += sc(5);
            DrawTextW(d->hDC, name.c_str(), -1, &r,
                      DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
    };
    for (auto& p : parts) {
        if (p.offset > last)
            segment(last, p.offset - last, true, tr(L"unallocated"));
        segment(p.offset, p.length, false, p.fs + L" " + p.letter);
        last = p.offset + p.length;
    }
    if (last < disk->size)
        segment(last, disk->size - last, true, tr(L"unallocated"));
}
UINT_PTR CALLBACK fileDialogTestHook(HWND h, UINT m, WPARAM, LPARAM l) {
    if (m == WM_INITDIALOG) {
        HWND dialog = GetParent(h);
        SetWindowLongPtrW(dialog, GWL_EXSTYLE,
                          GetWindowLongPtrW(dialog, GWL_EXSTYLE) | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
        SetWindowPos(dialog, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (m == WM_NOTIFY && ((NMHDR*)l)->code == CDN_INITDONE) {
        ++testDialogsOpened;
        PostMessageW(GetParent(h), WM_COMMAND, IDCANCEL, 0);
    }
    return 0;
}
std::wstring chooseFile(HWND owner, bool save, const std::wstring& initial = L"", bool boot = false) {
    std::vector<wchar_t> buf(32768), previousDirectory(32768);
    DWORD previousLength = GetCurrentDirectoryW((DWORD)previousDirectory.size(), previousDirectory.data());
    struct RestoreDirectory {
        std::wstring path;
        ~RestoreDirectory() {
            if (!path.empty())
                SetCurrentDirectoryW(path.c_str());
        }
    } restoreDirectory{previousLength && previousLength < previousDirectory.size()
                           ? std::wstring(previousDirectory.data(), previousLength)
                           : L""};
    // Keep the filename separate: a doubled separator in lpstrFile causes FNERR_INVALIDFILENAME.
    auto directory = initial.find_last_of(L"\\/") == initial.npos ? config.dir : parent(initial);
    auto isDirectory = [](const std::wstring& path) {
        DWORD a = GetFileAttributesW(path.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    };
    if (!isDirectory(directory))
        directory = isDirectory(config.dir) ? config.dir : exeDir();
    std::vector<wchar_t> canonical(32768);
    DWORD length = GetFullPathNameW(directory.c_str(), 32768, canonical.data(), nullptr);
    if (length && length < 32768)
        directory.assign(canonical.data(), length);
    wcsncpy_s(buf.data(), buf.size(), filename(initial).c_str(), _TRUNCATE);
    OPENFILENAMEW of{};
    of.lStructSize = sizeof(of);
    of.hwndOwner = owner;
    of.lpstrFile = buf.data();
    of.nMaxFile = 32768;
    of.lpstrFilter = boot
                         ? L"Boot image\0*.img;*.bin;*.com\0All files\0*.*\0\0"
                         : L"Disk images\0*.img;*.ima;*.raw;*.bin;*.gz;*.zst;*.sbu;*.iso\0All files\0*.*\0\0";
    of.lpstrInitialDir = directory.c_str();
    of.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? 0 : OFN_FILEMUSTEXIST);
    if (save)
        of.lpstrDefExt = L"img";
    if (testFileDialogs) {
        testDialogName = buf.data();
        testDialogDirectory = directory;
        of.Flags |= OFN_ENABLEHOOK;
        of.lpfnHook = fileDialogTestHook;
    }
    if (save ? GetSaveFileNameW(&of) : GetOpenFileNameW(&of))
        return buf.data();
    DWORD error = CommDlgExtendedError();
    require(error == 0, tr(L"file_dialog_error") + std::to_wstring(error));
    return {};
}
std::wstring chooseFolder(HWND owner) {
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    std::wstring title = tr(L"iso_source");
    bi.lpszTitle = title.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    auto pid = SHBrowseForFolderW(&bi);
    if (!pid)
        return {};
    wchar_t path[MAX_PATH]{};
    BOOL ok = SHGetPathFromIDListW(pid, path);
    CoTaskMemFree(pid);
    return ok ? path : L"";
}
void setBusy(bool value) {
    busy = value;
    for (auto c : children) {
        int id = GetDlgCtrlID(c);
        if ((id >= NAV && id < NAV + 8) || (id >= SOURCE && id <= COMPARE) ||
            (id >= REFRESH && id <= ADMIN) || id == START || id == ISO_OPTIONS)
            EnableWindow(c, !value);
    }
    EnableWindow(GetDlgItem(mainWnd, PAUSE), value);
    EnableWindow(GetDlgItem(mainWnd, CANCEL), value);
    if (isAdmin())
        EnableWindow(GetDlgItem(mainWnd, ADMIN), FALSE);
}
struct Modal {
    HWND wnd = nullptr;
    bool done = false, result = false;
    std::function<void(HWND)> init;
    std::function<void(HWND, int, int)> command;
    std::function<void()> onCancel;
    std::function<void(HWND, UINT, WPARAM, LPARAM)> async;
};
void render();
void requestRender() {
    if (!renderPending) {
        renderPending = true;
        PostMessageW(mainWnd, RENDER_MSG, 0, 0);
    }
}
void startOperation();
LRESULT CALLBACK ModalProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto state = (Modal*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (m == WM_NCCREATE) {
        state = (Modal*)((CREATESTRUCTW*)l)->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)state);
        state->wnd = h;
    }
    if (m == WM_CREATE) {
        state->init(h);
        return 0;
    }
    if (m == WM_COMMAND && state) {
        int id = LOWORD(w);
        if (id == IDCANCEL) {
            if (state->onCancel)
                state->onCancel();
            else
                state->done = true;
            return 0;
        }
        state->command(h, id, HIWORD(w));
        return 0;
    }
    if (m == WM_CLOSE && state) {
        if (state->onCancel)
            state->onCancel();
        else
            state->done = true;
        return 0;
    }
    if (m >= WM_APP && state && state->async) {
        state->async(h, m, w, l);
        return 0;
    }
    if (m == WM_NOTIFY && state) {
        auto n = (NMHDR*)l;
        if (n->idFrom == 5201 && n->code == NM_DBLCLK)
            state->command(h, 5203, BN_CLICKED);
        return 0;
    }
    if (m == WM_DRAWITEM) {
        drawButton((DRAWITEMSTRUCT*)l);
        return TRUE;
    }
    if (m == WM_MEASUREITEM) {
        ((MEASUREITEMSTRUCT*)l)->itemHeight = sc(24);
        return TRUE;
    }
    if (m == WM_CTLCOLORSTATIC || m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX || m == WM_CTLCOLORBTN)
        return colours(m, w, l);
    if (m == WM_ERASEBKGND) {
        RECT r;
        GetClientRect(h, &r);
        FillRect((HDC)w, &r, bgBrush);
        return 1;
    }
    return DefWindowProcW(h, m, w, l);
}
bool modal(const std::wstring& title, int width, int height, Modal& state) {
    RECT p;
    GetWindowRect(mainWnd, &p);
    int x = p.left + (p.right - p.left - sc(width)) / 2, y = p.top + (p.bottom - p.top - sc(height)) / 2;
    HWND h = CreateWindowExW(WS_EX_DLGMODALFRAME, L"SoftBlogUSBModal", title.c_str(),
                             WS_CAPTION | WS_SYSMENU | WS_POPUP, x, y, sc(width), sc(height), mainWnd,
                             nullptr, inst, &state);
    require(h != nullptr, L"Cannot create dialog");
    EnableWindow(mainWnd, FALSE);
    ShowWindow(h, SW_SHOW);
    MSG msg;
    while (!state.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            if (state.onCancel)
                state.onCancel();
            else
                state.done = true;
            continue;
        }
        if (!IsDialogMessageW(h, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    DestroyWindow(h);
    EnableWindow(mainWnd, TRUE);
    SetForegroundWindow(mainWnd);
    return state.result;
}
bool confirm(const Disk& d) {
    Modal state;
    state.init = [&](HWND h) {
        add(h, 0, L"STATIC", tr(L"confirm_warning"), 24, 20, 670, 58, SS_NOPREFIX);
        add(h, 0, L"EDIT", diskDetails(d), 24, 88, 670, 126, ES_READONLY | ES_MULTILINE | WS_VSCROLL);
        std::wstring parts;
        for (auto& p : d.parts)
            parts += L"#" + std::to_wstring(p.number) + L" " + p.letter + L" " + p.fs + L" " + p.label +
                     L" " + bytes(p.length, ru()) + L"\r\n";
        add(h, 0, L"EDIT", parts, 24, 224, 670, 86, ES_READONLY | ES_MULTILINE | WS_VSCROLL);
        add(h, 0, L"STATIC", tr(L"confirm_word"), 24, 328, 400, 24);
        add(h, 5000, L"EDIT", L"", 24, 356, 280, 32, WS_TABSTOP | ES_AUTOHSCROLL);
        auto b = button(5001, tr(L"confirm_action"), 330, 356, 364, 38, h);
        EnableWindow(b, FALSE);
        button(IDCANCEL, tr(L"back"), 550, 410, 144, 34, h);
        SetFocus(GetDlgItem(h, 5000));
    };
    state.command = [&](HWND h, int id, int code) {
        if (id == 5000 && code == EN_CHANGE)
            EnableWindow(GetDlgItem(h, 5001), text(GetDlgItem(h, 5000)) == L"ERASE");
        if (id == 5001 && text(GetDlgItem(h, 5000)) == L"ERASE") {
            state.result = true;
            state.done = true;
        }
    };
    return modal(tr(L"confirm_title"), 736, 500, state);
}
void isoOptions() {
    Modal state;
    state.init = [&](HWND h) {
        add(h, 0, L"STATIC", tr(L"iso_warning"), 22, 18, 690, 60, SS_NOPREFIX);
        add(h, 0, L"STATIC", tr(L"iso_source"), 22, 90, 600, 22);
        std::wstring src;
        for (auto& s : isoPaths)
            src += s + L"\r\n";
        add(h, 5100, L"EDIT", src, 22, 116, 690, 76, ES_MULTILINE | ES_READONLY | WS_VSCROLL);
        button(5101, tr(L"iso_folder"), 22, 202, 210, 34, h);
        button(5102, tr(L"iso_files"), 244, 202, 210, 34, h);
        add(h, 0, L"STATIC", tr(L"iso_label"), 22, 254, 250, 22);
        add(h, 5103, L"EDIT", isoLabel, 22, 280, 300, 32, ES_AUTOHSCROLL | WS_TABSTOP);
        add(h, 0, L"STATIC", tr(L"iso_systems"), 350, 254, 340, 22);
        combo(5104, {L"ISO 9660", L"ISO 9660 + Joliet", L"UDF", L"ISO 9660 + Joliet + UDF"},
              isoSystems == 1   ? 0
              : isoSystems == 3 ? 1
              : isoSystems == 4 ? 2
                                : 3,
              350, 280, 362, 150, h);
        add(h, 0, L"STATIC", tr(L"iso_boot"), 22, 330, 680, 22);
        add(h, 5105, L"EDIT", isoBoot, 22, 356, 560, 32, ES_AUTOHSCROLL | WS_TABSTOP);
        button(5106, tr(L"browse"), 594, 354, 118, 36, h);
        add(h, 0, L"STATIC", tr(L"iso_boot_warning"), 22, 406, 690, 68, SS_NOPREFIX);
        button(5107, tr(L"ok"), 558, 484, 154, 38, h);
    };
    state.command = [&](HWND h, int id, int) {
        try {
            if (id == 5101) {
                auto p = chooseFolder(h);
                if (!p.empty()) {
                    isoPaths = {p};
                    SetDlgItemTextW(h, 5100, p.c_str());
                }
            }
            if (id == 5102) {
                std::vector<wchar_t> buf(65536);
                OPENFILENAMEW f{};
                f.lStructSize = sizeof(f);
                f.hwndOwner = h;
                f.lpstrFile = buf.data();
                f.nMaxFile = (DWORD)buf.size();
                f.lpstrFilter = L"All files\0*.*\0\0";
                f.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
                if (GetOpenFileNameW(&f)) {
                    isoPaths.clear();
                    std::wstring first = buf.data();
                    auto p = buf.data() + first.size() + 1;
                    if (!*p)
                        isoPaths.push_back(first);
                    else
                        while (*p) {
                            isoPaths.push_back(first + L"\\" + p);
                            p += wcslen(p) + 1;
                        }
                    std::wstring names;
                    for (auto& s : isoPaths)
                        names += s + L"\r\n";
                    SetDlgItemTextW(h, 5100, names.c_str());
                }
            }
            if (id == 5106) {
                auto p = chooseFile(h, false, L"", true);
                if (!p.empty())
                    SetDlgItemTextW(h, 5105, p.c_str());
            }
            if (id == 5107) {
                isoLabel = text(GetDlgItem(h, 5103));
                isoBoot = text(GetDlgItem(h, 5105));
                int index = (int)SendDlgItemMessageW(h, 5104, CB_GETCURSEL, 0, 0);
                isoSystems = index == 0 ? 1 : index == 1 ? 3 : index == 2 ? 4 : 7;
                state.result = true;
                state.done = true;
            }
        } catch (const Error& e) {
            MessageBoxW(h, e.wide.c_str(), tr(L"error").c_str(), MB_ICONERROR);
        }
    };
    modal(tr(L"iso_title"), 756, 580, state);
}
void infoDialog(const std::wstring& title, const std::wstring& value) {
    Modal state;
    state.init = [&](HWND h) {
        add(h, 0, L"EDIT", value, 20, 18, 716, 482,
            ES_READONLY | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP);
        button(IDCANCEL, tr(L"ok"), 592, 518, 144, 36, h);
    };
    state.command = [](HWND, int, int) {};
    modal(title, 780, 612, state);
}
std::wstring logPath() {
    return parent(config.path) + L"operations.log";
}
void log(const std::wstring& operation, const std::wstring& path, const std::wstring& device, const Result& r,
         const std::wstring& status, double elapsed) {
    if (!config.log)
        return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t date[80];
    swprintf_s(date, L"%04u-%02u-%02u %02u:%02u:%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
               t.wSecond);
    std::wstring s = std::wstring(date) + L" | " + operation + L" | " + status + L"\r\nUSB: " + device +
                     L"\r\nImage: " + path + L"\r\nBytes: " + std::to_wstring(r.bytes) + L"; stored: " +
                     std::to_wstring(r.stored) + L"; unreadable: " + std::to_wstring(r.bad) + L"; seconds: " +
                     std::to_wstring(elapsed) + L"; B/s: " +
                     std::to_wstring(elapsed > 0 ? r.bytes / elapsed : 0) + L"\r\n" + config.hash + L": " +
                     r.digest + L"\r\n\r\n";
    saveText(logPath(), s, true);
}
struct Done {
    bool ok = false;
    std::wstring text;
    Result result;
};
void runJob(const std::function<Result(Control&)>& fn, const std::wstring& operation,
            const std::wstring& path, const std::wstring& device) {
    control = std::make_unique<Control>();
    control->onProgress = [](const Progress& p) {
        auto copy = new Progress(p);
        if (!PostMessageW(mainWnd, PROGRESS_MSG, 0, (LPARAM)copy))
            delete copy;
    };
    setBusy(true);
    SetDlgItemTextW(mainWnd, STATUS, tr(L"checking").c_str());
    SendDlgItemMessageW(mainWnd, PROGRESS, PBM_SETPOS, 0, 0);
    worker = std::thread([=]() {
        auto done = new Done;
        auto begin = GetTickCount64();
        if (config.sleep)
            SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
        try {
            done->result = fn(*control);
            done->ok = true;
            done->text = done->result.message;
        } catch (const Error& e) {
            done->text = e.wide;
        } catch (const std::exception& e) {
            done->text = wide(e.what());
        }
        SetThreadExecutionState(ES_CONTINUOUS);
        try {
            log(operation, path, device, done->result, done->ok ? done->text : L"ERROR: " + done->text,
                (GetTickCount64() - begin) / 1000.);
        } catch (const Error& e) {
            done->text += L"\r\nLog: " + e.wide;
        }
        PostMessageW(mainWnd, DONE_MSG, 0, (LPARAM)done);
    });
}
Options options() {
    Options o;
    o.buffer = config.buffer * 1024 * 1024;
    o.retries = config.retries;
    int levels[] = {0, 1, 3, 9};
    o.level = levels[config.level];
    o.hash = config.hash;
    o.verify = config.verify;
    o.sleep = config.sleep;
    return o;
}
void browserDialog(std::shared_ptr<Reader> reader, ImageInfo info) {
    Modal state;
    std::thread extraction;
    std::unique_ptr<Control> extractCtl;
    std::unique_ptr<Browser> browser;
    std::vector<Entry> entries;
    std::vector<u64> stack;
    int part = 0;
    HWND list = nullptr;
    auto fill = [&](HWND h) {
        ListView_DeleteAllItems(list);
        entries = browser->list(stack.back());
        for (size_t i = 0; i < entries.size(); i++) {
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = (int)i;
            item.pszText = (LPWSTR)entries[i].name.c_str();
            ListView_InsertItem(list, &item);
            auto s = entries[i].directory ? tr(L"folder") : bytes(entries[i].size, ru());
            ListView_SetItemText(list, (int)i, 1, (LPWSTR)s.c_str());
        }
        EnableWindow(GetDlgItem(h, 5202), stack.size() > 1);
    };
    auto selectPart = [&](HWND h) {
        part = (int)SendDlgItemMessageW(h, 5200, CB_GETCURSEL, 0, 0);
        if (part < 0 || part >= (int)info.parts.size())
            return;
        try {
            browser = browse(*reader, info.parts[part]);
            stack = {browser->root()};
            fill(h);
            EnableWindow(GetDlgItem(h, 5203), TRUE);
        } catch (const Error&) {
            browser.reset();
            entries.clear();
            ListView_DeleteAllItems(list);
            EnableWindow(GetDlgItem(h, 5203), FALSE);
        }
    };
    state.init = [&](HWND h) {
        add(h, 0, L"STATIC", tr(L"browse_supported"), 20, 16, 790, 64, SS_NOPREFIX);
        add(h, 0, L"STATIC", tr(L"choose_partition"), 20, 92, 790, 22);
        std::vector<std::wstring> parts;
        for (auto& p : info.parts)
            parts.push_back(L"#" + std::to_wstring(p.number) + L" " + p.fs + L" " + p.label + L" " +
                            bytes(p.length, ru()));
        combo(5200, parts, 0, 20, 120, 790, 180, h);
        list = add(h, 5201, WC_LISTVIEWW, L"", 20, 168, 790, 340,
                   LVS_REPORT | LVS_SINGLESEL | WS_TABSTOP | WS_BORDER);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        ListView_SetBkColor(list, panel);
        ListView_SetTextBkColor(list, panel);
        ListView_SetTextColor(list, fg);
        LVCOLUMNW c{};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.cx = sc(560);
        auto name = tr(L"name");
        c.pszText = (LPWSTR)name.c_str();
        ListView_InsertColumn(list, 0, &c);
        auto size = tr(L"file_size");
        c.cx = sc(200);
        c.pszText = (LPWSTR)size.c_str();
        ListView_InsertColumn(list, 1, &c);
        button(5202, tr(L"up"), 20, 526, 210, 36, h);
        button(5203, tr(L"extract"), 244, 526, 250, 36, h);
        button(IDCANCEL, tr(L"ok"), 666, 526, 144, 36, h);
        selectPart(h);
    };
    state.command = [&](HWND h, int id, int code) {
        try {
            if (id == 5200 && code == CBN_SELCHANGE)
                selectPart(h);
            if (id == 5202 && stack.size() > 1) {
                stack.pop_back();
                fill(h);
            }
            if (id == 5203 && browser) {
                int chosen = ListView_GetNextItem(list, -1, LVNI_SELECTED);
                if (chosen < 0)
                    return;
                auto e = entries[chosen];
                if (e.directory) {
                    stack.push_back(e.id);
                    fill(h);
                } else {
                    auto dest = chooseFile(h, true, config.dir + L"\\" + e.name);
                    if (!dest.empty()) {
                        extractCtl = std::make_unique<Control>();
                        extractCtl->onProgress = [h](const Progress& p) {
                            auto copy = new Progress(p);
                            if (!PostMessageW(h, WM_APP + 22, 0, (LPARAM)copy))
                                delete copy;
                        };
                        for (int id : {5200, 5201, 5202, 5203})
                            EnableWindow(GetDlgItem(h, id), FALSE);
                        extraction = std::thread([&, e, dest, h]() {
                            auto message = new std::wstring;
                            try {
                                browser->extract(e, dest, *extractCtl);
                                *message = L"OK";
                            } catch (const Error& err) {
                                *message = err.wide;
                            } catch (const std::exception& err) {
                                *message = wide(err.what());
                            }
                            PostMessageW(h, WM_APP + 21, 0, (LPARAM)message);
                        });
                    }
                }
            }
        } catch (const Error& e) {
            MessageBoxW(h, e.wide.c_str(), tr(L"error").c_str(), MB_ICONERROR);
        }
    };
    state.onCancel = [&]() {
        if (extraction.joinable())
            extractCtl->cancel = true;
        else
            state.done = true;
    };
    state.async = [&](HWND h, UINT message, WPARAM, LPARAM l) {
        if (message == WM_APP + 22) {
            std::unique_ptr<Progress> p((Progress*)l);
            auto title = tr(L"extract") + L" " +
                         std::to_wstring(p->total ? (u64)((long double)p->done / p->total * 100) : 0) + L"%";
            SetWindowTextW(h, title.c_str());
        }
        if (message == WM_APP + 21) {
            std::unique_ptr<std::wstring> result((std::wstring*)l);
            if (extraction.joinable())
                extraction.join();
            SetWindowTextW(h, tr(L"files").c_str());
            for (int id : {5200, 5201, 5203})
                EnableWindow(GetDlgItem(h, id), TRUE);
            EnableWindow(GetDlgItem(h, 5202), stack.size() > 1);
            MessageBoxW(h,
                        (*result == L"OK"          ? tr(L"completed")
                         : *result == L"CANCELLED" ? tr(L"cancelled")
                                                   : *result)
                            .c_str(),
                        L"SoftBlog USB Image", *result == L"OK" ? MB_OK : MB_ICONINFORMATION);
        }
    };
    modal(tr(L"files"), 852, 628, state);
    if (extraction.joinable()) {
        extractCtl->cancel = true;
        extraction.join();
    }
}
void inspectImage() {
    auto path = field(PATH);
    require(!path.empty(), tr(L"select_image"));
    runJob(
        [path](Control& ctl) {
            auto r = std::shared_ptr<Reader>(openImage(path, &ctl).release());
            auto i = inspect(*r);
            pendingReader = r;
            pendingInfo = i;
            Result result;
            result.bytes = i.logical;
            result.stored = i.stored;
            result.bad = i.bad;
            result.message = describe(i, ru());
            return result;
        },
        tr(L"nav_browse"), path, L"");
}
void startOperation() {
    auto path = field(PATH);
    Options o = options();
    int mode = page, fmt = formatIndex;
    Disk src, dst;
    bool haveSource = false;
    auto p = selected();
    if (p) {
        src = *p;
        haveSource = true;
    }
    u64 base = 0, length = 0;
    if (haveSource) {
        length = src.size;
        if (scopeIndex > 0) {
            require(scopeIndex <= (int)src.parts.size(), tr(L"select_usb"));
            base = src.parts[scopeIndex - 1].offset;
            length = src.parts[scopeIndex - 1].length;
        }
    }
    if (mode == 4) {
        inspectImage();
        return;
    }
    if (mode != 2)
        require(!path.empty(), tr(L"select_image"));
    if (mode == 0) {
        auto name = lower(path);
        auto suffix = [&](const std::wstring& e) {
            return name.size() >= e.size() && name.substr(name.size() - e.size()) == e;
        };
        bool matches = fmt == 0   ? (suffix(L".img") || suffix(L".ima") || suffix(L".raw") || suffix(L".bin"))
                       : fmt == 1 ? suffix(L".gz")
                       : fmt == 2 ? suffix(L".zst")
                       : (fmt == 3 || fmt == 4) ? suffix(L".sbu")
                                                : suffix(L".iso");
        require(matches, tr(L"filename_format"));
    }
    if (mode == 0 && fmt == 5) {
        if (isoPaths.empty()) {
            if (haveSource) {
                auto it = std::find_if(src.parts.begin(), src.parts.end(),
                                       [](auto& p) { return !p.letter.empty(); });
                if (scopeIndex > 0)
                    it = src.parts.begin() + scopeIndex - 1;
                if (it != src.parts.end() && !it->letter.empty())
                    isoPaths = {it->letter.substr(0, it->letter.find(L' '))};
            }
            if (isoPaths.empty()) {
                isoOptions();
                if (isoPaths.empty())
                    return;
            }
        }
        auto paths = isoPaths;
        auto label = isoLabel, boot = isoBoot;
        int systems = isoSystems;
        for (auto& item : paths) {
            auto in = lower(item), out = lower(path);
            if (!in.empty() && in.back() != L'\\')
                in += L'\\';
            require(out.rfind(in, 0) != 0, L"ISO output must be outside its source folder");
        }
        runJob(
            [=](Control& ctl) {
                createIso(paths, path, label, systems, boot, ctl);
                Result r;
                r.message = L"Image created";
                File f(path);
                r.bytes = r.stored = f.size();
                return r;
            },
            tr(L"nav_create") + L" ISO", path, L"");
        return;
    }
    if (mode == 0 || mode == 1 || mode == 2 || (mode == 3 && checked(COMPARE)))
        require(haveSource, tr(L"select_usb"));
    if (mode == 1)
        dst = src;
    if (mode == 2) {
        int t = selection(TARGET);
        require(t >= 0 && t < (int)devices.size(), tr(L"select_target"));
        dst = devices[t];
        require(dst.identity() != src.identity(), tr(L"same_device"));
        require(dst.logical == src.logical, L"Logical sector size mismatch");
        require(length <= dst.size, L"Destination is smaller than source");
    }
    if (mode == 1 || mode == 2) {
        require(dst.protectionKnown && !dst.protectedDisk && !dst.readOnly, tr(L"protected"));
        if (mode == 1) {
            rejectSameDisk(path, dst);
            auto ext = lower(path);
            if (ext.size() >= 4 && ext.substr(ext.size() - 4) == L".iso")
                if (MessageBoxW(mainWnd, tr(L"iso_restore_warning").c_str(), L"SoftBlog USB Image",
                                MB_YESNO | MB_ICONWARNING) != IDYES)
                    return;
        }
        if (!confirm(dst))
            return;
    }
    if (mode == 0) {
        require(isAdmin(), tr(L"admin_hint"));
        o.rescue = checked(RESCUE);
        o.gentle = checked(GENTLE);
        bool resume = checked(RESUME);
        if (fmt == 3 && MessageBoxW(mainWnd, tr(L"compact_note").c_str(), L"SoftBlog USB Image",
                                    MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
            return;
        rejectSameDisk(path, src);
        runJob(
            [=](Control& ctl) {
                auto d = revalidate(src, false);
                VolumeLocks locks(d, false);
                RawReader source(d.interfacePath, base, length, d.logical);
                return backup(source, path, o, ctl, fmt == 3, resume,
                              d.identity() + L"|" + std::to_wstring(base) + L"|" + std::to_wstring(length));
            },
            tr(L"nav_create"), path, src.identity());
    } else if (mode == 1) {
        require(isAdmin(), tr(L"admin_hint"));
        runJob(
            [=](Control& ctl) {
                auto image = openImage(path, &ctl);
                require(image->size() <= length, L"Image is larger than target");
                auto info = inspect(*image);
                require(info.sector == dst.logical, L"Image and USB sector sizes differ");
                auto preflight = verifyImage(path, o, ctl);
                require(preflight.bad == 0,
                        L"Image contains unreadable source sectors; use a complete backup");
                auto d = revalidate(dst, true);
                rejectSameDisk(path, d);
                VolumeLocks locks(d, true);
                d = revalidate(d, true);
                File target(d.interfacePath, true);
                require(target.size() == d.size, L"Device capacity changed after confirmation");
                auto r = restore(*image, target, base, length, o, ctl, base == 0);
                DWORD n;
                DeviceIoControl(target.handle(), IOCTL_DISK_UPDATE_PROPERTIES, nullptr, 0, nullptr, 0, &n,
                                nullptr);
                return r;
            },
            tr(L"nav_restore"), path, dst.identity());
    } else if (mode == 2) {
        require(isAdmin(), tr(L"admin_hint"));
        bool compact = checked(COMPACT);
        runJob(
            [=](Control& ctl) {
                auto a = revalidate(src, false), b = revalidate(dst, true);
                VolumeLocks sourceLocks(a, false), targetLocks(b, true);
                RawReader source(a.interfacePath, base, length, a.logical);
                File target(b.interfacePath, true);
                require(target.size() == b.size, L"Device capacity changed after confirmation");
                Result result;
                if (!compact)
                    result = restore(source, target, 0, b.size, o, ctl, true);
                else {
                    struct CompactReader : Reader {
                        Reader& src;
                        std::vector<Range> ranges;
                        CompactReader(Reader& r) : src(r) {
                            std::wstring notes;
                            ranges = compactRanges(r, inspect(r), notes);
                        }
                        u64 size() const override {
                            return src.size();
                        }
                        u32 sector() const override {
                            return src.sector();
                        }
                        void read(u64 off, void* p, u32 n) override {
                            memset(p, 0, n);
                            for (auto& r : ranges) {
                                if (r.offset >= off + n)
                                    break;
                                if (r.offset + r.length <= off)
                                    continue;
                                u64 begin = std::max(off, r.offset),
                                    end = std::min(off + n, r.offset + r.length);
                                src.read(begin, (u8*)p + begin - off, (u32)(end - begin));
                            }
                        }
                    } image(source);
                    result = restore(image, target, 0, b.size, o, ctl, true);
                }
                DWORD n;
                DeviceIoControl(target.handle(), IOCTL_DISK_UPDATE_PROPERTIES, nullptr, 0, nullptr, 0, &n,
                                nullptr);
                return result;
            },
            tr(L"nav_clone"), L"", src.identity() + L" -> " + dst.identity());
    } else if (mode == 3) {
        bool cmp = checked(COMPARE);
        runJob(
            [=](Control& ctl) {
                auto result = verifyImage(path, o, ctl);
                if (cmp) {
                    auto d = revalidate(src, false);
                    VolumeLocks locks(d, false);
                    RawReader device(d.interfacePath, base, length, d.logical);
                    auto image = openImage(path, &ctl);
                    return compare(*image, device, o, ctl);
                }
                return result;
            },
            tr(L"nav_verify"), path, cmp ? src.identity() : L"");
    }
}
void render() {
    building = true;
    for (int id : {RESCUE, GENTLE, RESUME, COMPACT, COMPARE})
        if (GetDlgItem(mainWnd, id))
            formFlags[id] = checked(id);
    std::wstring path = GetDlgItem(mainWnd, PATH) ? field(PATH) : L"";
    for (auto c : children)
        DestroyWindow(c);
    children.clear();
    palette();
    RECT cr;
    GetClientRect(mainWnd, &cr);
    int width = unsc(cr.right), actualHeight = unsc(cr.bottom), height = std::max(860, actualHeight), x = 238,
        w = width - x - 28;
    contentHeight = height;
    scrollY = std::clamp(scrollY, 0, std::max(0, height - actualHeight));
    SCROLLINFO si{sizeof(si), SIF_RANGE | SIF_PAGE | SIF_POS, 0, height - 1, (UINT)actualHeight, scrollY, 0};
    SetScrollInfo(mainWnd, SB_VERT, &si, TRUE);
    button(ADMIN, tr(isAdmin() ? L"admin_active" : L"admin"), width - 285, 20, 260, 36);
    if (isAdmin())
        EnableWindow(GetDlgItem(mainWnd, ADMIN), FALSE);
    for (int i = 0; i < 8; i++)
        button(NAV + i, tr(navKeys[i]), 16, 104 + i * 48, 194, 40);
    label(0, L"1.0.1  |  MIT", 26, height - 44, 170, 22);
    auto name = label(0, tr(navKeys[page]), x, 96, w, 34);
    SendMessageW(name, WM_SETFONT, (WPARAM)titleFont, TRUE);
    label(0, tr(hintKeys[page]), x, 138, w, 48);
    if (page <= 5) {
        label(0,
              tr(page == 1                ? L"destination"
                 : page == 2 || page == 0 ? L"source"
                                          : L"device"),
              x, 188, w - 130);
        combo(SOURCE, {}, 0, x, 212, w - 132);
        button(REFRESH, tr(L"refresh"), x + w - 120, 210, 120);
        label(0, tr(L"scope"), x, 254, page == 2 ? w / 2 - 12 : w);
        combo(SCOPE, {}, 0, x, 278, page == 2 ? w / 2 - 12 : w);
        if (page == 2) {
            label(0, tr(L"target"), x + w / 2 + 8, 254, w / 2 - 8);
            combo(TARGET, {}, 0, x + w / 2 + 8, 278, w / 2 - 8);
        }
        add(mainWnd, INFO, L"EDIT", L"", x, 320, w, 74, ES_READONLY | ES_MULTILINE | WS_VSCROLL);
        add(mainWnd, MAP, L"STATIC", L"", x, 406, w, 26, SS_OWNERDRAW);
        populateDisks(false);
        if (page <= 4 && page != 2) {
            label(0, tr(page == 0 ? L"output_file" : L"image_file"), x, 450, w);
            add(mainWnd, PATH, L"EDIT", path, x, 474, w - 132, 32, ES_AUTOHSCROLL | WS_TABSTOP);
            button(BROWSE, tr(L"browse"), x + w - 120, 472, 120);
        }
        if (page == 0) {
            label(0, tr(L"format"), x, 518, w / 2);
            combo(FORMAT, formats(), formatIndex, x, 542, w / 2 - 8);
            label(0, tr(L"compression"), x + w / 2 + 8, 518, w / 2 - 8);
            combo(LEVEL, levels(), config.level, x + w / 2 + 8, 542, w / 2 - 8);
            button(ISO_OPTIONS, tr(L"iso_options"), x, 584, w);
            ShowWindow(GetDlgItem(mainWnd, ISO_OPTIONS), formatIndex == 5 ? SW_SHOW : SW_HIDE);
            tick(RESCUE, tr(L"rescue"), x, 584, w, formFlags[RESCUE]);
            tick(GENTLE, tr(L"gentle"), x, 610, w, formFlags[GENTLE]);
            tick(RESUME, tr(L"resume"), x, 636, w, formFlags[RESUME]);
            for (int id : {RESCUE, GENTLE, RESUME})
                ShowWindow(GetDlgItem(mainWnd, id), formatIndex == 5 ? SW_HIDE : SW_SHOW);
        }
        if (page == 1)
            label(0, tr(L"larger_target"), x, 526, w, 88);
        if (page == 2) {
            tick(COMPACT, tr(L"compact_clone"), x, 466, w, formFlags[COMPACT]);
            label(0, tr(L"compact_note"), x, 514, w, 78);
        }
        if (page == 3) {
            tick(COMPARE, tr(L"compare_usb"), x, 522, w, formFlags[COMPARE]);
            label(0, tr(L"no_checksum"), x, 564, w, 58);
        }
        if (page == 4)
            label(0, tr(L"browse_supported"), x, 526, w, 84);
        if (page == 5) {
            auto d = selected();
            add(mainWnd, DEVICE_DETAILS, L"EDIT", d ? partitionDetails(*d) : tr(L"no_usb"), x, 454, w, 190,
                ES_MULTILINE | ES_READONLY | WS_VSCROLL);
        }
    } else if (page == 6) {
        int row = 196, left = x + 320, cw = w - 320;
        label(0, tr(L"language"), x, row, 310);
        combo(LANG, {L"Русский", L"English"}, ru() ? 0 : 1, left, row - 4, cw);
        row += 46;
        label(0, tr(L"theme"), x, row, 310);
        combo(THEME, {tr(L"theme_system"), tr(L"theme_light"), tr(L"theme_dark")}, config.theme, left,
              row - 4, cw);
        row += 46;
        label(0, tr(L"buffer"), x, row, 310);
        combo(BUFFER, {L"1 MB", L"4 MB", L"8 MB", L"16 MB"},
              config.buffer == 1   ? 0
              : config.buffer == 4 ? 1
              : config.buffer == 8 ? 2
                                   : 3,
              left, row - 4, cw);
        row += 46;
        label(0, tr(L"retries"), x, row, 310);
        combo(RETRIES, {L"0", L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8", L"9", L"10"}, config.retries,
              left, row - 4, cw);
        row += 46;
        label(0, tr(L"algorithm"), x, row, 310);
        int hashIndex = config.hash == L"SHA512" ? 1
                        : config.hash == L"SHA1" ? 2
                        : config.hash == L"MD5"  ? 3
                                                 : 0;
        combo(HASH, {L"SHA-256", L"SHA-512", L"SHA-1", L"MD5"}, hashIndex, left, row - 4, cw);
        row += 46;
        label(0, tr(L"compression"), x, row, 310);
        combo(LEVEL, levels(), config.level, left, row - 4, cw);
        row += 46;
        label(0, tr(L"default_format"), x, row, 310);
        combo(DEFAULT_FORMAT, formats(), config.format, left, row - 4, cw);
        row += 46;
        tick(VERIFY, tr(L"auto_verify"), x, row, w, config.verify);
        row += 29;
        tick(SOUND, tr(L"sound"), x, row, w, config.sound);
        row += 29;
        tick(SLEEP, tr(L"sleep"), x, row, w, config.sleep);
        row += 29;
        tick(LOGGING, tr(L"logging"), x, row, w, config.log);
        row += 38;
        label(0, tr(L"default_dir"), x, row, w);
        row += 26;
        add(mainWnd, DEFAULT_DIR, L"EDIT", config.dir, x, row, w - 132, 32, ES_AUTOHSCROLL | WS_TABSTOP);
        button(DEFAULT_DIR_BROWSE, tr(L"browse"), x + w - 120, row - 2, 120);
        button(DEFAULTS, tr(L"defaults"), x, height - 66, 260);
        button(LOG_VIEW, tr(L"log_view"), x + 272, height - 66, 220);
    } else {
        label(0, tr(L"about_text"), x, 200, w, 300);
        label(0, tr(L"github_note"), x, 524, w, 60);
        button(WEBSITE, tr(L"website"), x, 614, 230, 40);
        button(HELP, tr(L"help"), x + 248, 614, 230, 40);
        button(GITHUB, tr(L"github"), x + 496, 614, 230, 40);
    }
    if (page <= 4) {
        int y = height - 150;
        button(START,
               tr(page == 0   ? L"start_create"
                  : page == 1 ? L"start_restore"
                  : page == 2 ? L"start_clone"
                  : page == 3 ? L"start_verify"
                              : L"start_browse"),
               x, y, 278, 40);
        button(PAUSE, tr(L"pause"), x + w - 258, y, 124, 40);
        button(CANCEL, tr(L"cancel"), x + w - 124, y, 124, 40);
        EnableWindow(GetDlgItem(mainWnd, PAUSE), FALSE);
        EnableWindow(GetDlgItem(mainWnd, CANCEL), FALSE);
        add(mainWnd, PROGRESS, PROGRESS_CLASSW, L"", x, y + 52, w, 12, PBS_SMOOTH);
        SendDlgItemMessageW(mainWnd, PROGRESS, PBM_SETBARCOLOR, 0, accent);
        SendDlgItemMessageW(mainWnd, PROGRESS, PBM_SETBKCOLOR, 0, edge);
        label(STATUS, lastStatus.empty() ? tr(L"ready") : lastStatus, x, y + 76, w, 70);
    }
    building = false;
    setBusy(busy);
    InvalidateRect(mainWnd, nullptr, TRUE);
}
void settingsChanged(int id, int code) {
    if (code == CBN_SELCHANGE) {
        if (id == LANG) {
            config.lang = selection(LANG) == 0 ? L"ru" : L"en";
            loadLocale();
            requestRender();
        }
        if (id == THEME) {
            config.theme = selection(THEME);
            requestRender();
        }
        if (id == BUFFER) {
            int b[] = {1, 4, 8, 16};
            config.buffer = b[std::clamp(selection(BUFFER), 0, 3)];
        }
        if (id == RETRIES)
            config.retries = std::clamp(selection(RETRIES), 0, 10);
        if (id == HASH) {
            const wchar_t* h[] = {L"SHA256", L"SHA512", L"SHA1", L"MD5"};
            config.hash = h[std::clamp(selection(HASH), 0, 3)];
        }
        if (id == LEVEL)
            config.level = std::clamp(selection(LEVEL), 0, 3);
        if (id == DEFAULT_FORMAT) {
            config.format = std::clamp(selection(DEFAULT_FORMAT), 0, 5);
            formatIndex = config.format;
        }
        saveConfig();
    }
    if (code == BN_CLICKED) {
        if (id == VERIFY)
            config.verify = checked(VERIFY);
        if (id == SOUND)
            config.sound = checked(SOUND);
        if (id == SLEEP)
            config.sleep = checked(SLEEP);
        if (id == LOGGING)
            config.log = checked(LOGGING);
        saveConfig();
    }
    if (id == DEFAULT_DIR && code == EN_KILLFOCUS) {
        config.dir = field(DEFAULT_DIR);
        saveConfig();
    }
}
void logDialog() {
    std::wstring value = tr(L"log_empty");
    try {
        value = readText(logPath());
    } catch (...) {
    }
    Modal state;
    state.init = [&](HWND h) {
        add(h, 0, L"EDIT", value, 20, 20, 810, 470, ES_READONLY | ES_MULTILINE | WS_VSCROLL | WS_TABSTOP);
        button(LOG_EXPORT, tr(L"log_export"), 20, 510, 260, 36, h);
        button(LOG_CLEAR, tr(L"log_clear"), 294, 510, 260, 36, h);
        button(IDCANCEL, tr(L"ok"), 686, 510, 144, 36, h);
    };
    state.command = [&](HWND h, int id, int) {
        try {
            if (id == LOG_EXPORT) {
                auto path = chooseFile(h, true, L"operations.txt");
                if (!path.empty())
                    saveText(path, value);
            }
            if (id == LOG_CLEAR) {
                saveText(logPath(), L"");
                state.done = true;
            }
        } catch (const Error& e) {
            MessageBoxW(h, e.wide.c_str(), tr(L"error").c_str(), MB_ICONERROR);
        }
    };
    modal(tr(L"log_title"), 874, 606, state);
}
void paintWindow(HWND h, HDC dc) {
    RECT all;
    GetClientRect(h, &all);
    FillRect(dc, &all, bgBrush);
    RECT r;
    GetClientRect(h, &r);
    RECT header{0, sc(-scrollY), r.right, sc(76 - scrollY)};
    FillRect(dc, &header, panelBrush);
    HICON icon =
        (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, sc(46), sc(46), LR_DEFAULTCOLOR | LR_SHARED);
    DrawIconEx(dc, sc(22), sc(15 - scrollY), icon, sc(46), sc(46), 0, nullptr, DI_NORMAL);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, fg);
    SelectObject(dc, bold);
    RECT title{sc(82), sc(14 - scrollY), r.right - sc(320), sc(38 - scrollY)};
    DrawTextW(dc, L"SoftBlog USB Image", -1, &title, DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, font);
    SetTextColor(dc, muted);
    RECT sub{sc(82), sc(38 - scrollY), r.right - sc(290), sc(64 - scrollY)};
    auto s = tr(L"app_subtitle");
    DrawTextW(dc, s.c_str(), -1, &sub, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}
LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    try {
        switch (m) {
            case WM_CREATE:
                mainWnd = h;
                SetTimer(h, 2, 500, nullptr);
                render();
                return 0;
            case RENDER_MSG: {
                // A notification can arrive before the native drop-down has finished closing.
                for (HWND child : children) {
                    wchar_t cls[32]{};
                    if (GetClassNameW(child, cls, 32) && _wcsicmp(cls, L"ComboBox") == 0 &&
                        SendMessageW(child, CB_GETDROPPEDSTATE, 0, 0)) {
                        SetTimer(h, 3, 30, nullptr);
                        return 0;
                    }
                }
                renderPending = false;
                HWND focused = GetFocus();
                int focusId = focused && GetParent(focused) == h ? GetDlgCtrlID(focused) : 0;
                render();
                HWND replacement = focusId ? GetDlgItem(h, focusId) : nullptr;
                if (GetActiveWindow() == h && replacement && IsWindowEnabled(replacement))
                    SetFocus(replacement);
                return 0;
            }
            case WM_GETMINMAXINFO: {
                auto p = (MINMAXINFO*)l;
                p->ptMinTrackSize = {sc(1000), sc(600)};
                return 0;
            }
            case WM_SIZE:
                if (w != SIZE_MINIMIZED && !building) {
                    if (busy) {
                        RECT r;
                        GetClientRect(h, &r);
                        int x = sc(238), width = r.right - x - sc(28),
                            y = sc(std::max(860, unsc(r.bottom)) - 150 - scrollY);
                        MoveWindow(GetDlgItem(h, START), x, y, sc(278), sc(40), TRUE);
                        MoveWindow(GetDlgItem(h, PAUSE), x + width - sc(258), y, sc(124), sc(40), TRUE);
                        MoveWindow(GetDlgItem(h, CANCEL), x + width - sc(124), y, sc(124), sc(40), TRUE);
                        MoveWindow(GetDlgItem(h, PROGRESS), x, y + sc(52), width, sc(12), TRUE);
                        MoveWindow(GetDlgItem(h, STATUS), x, y + sc(76), width, sc(70), TRUE);
                    } else
                        requestRender();
                }
                return 0;
            case WM_DPICHANGED: {
                dpi = HIWORD(w);
                fonts();
                for (HWND child : children)
                    SendMessageW(child, WM_SETFONT, (WPARAM)font, TRUE);
                auto r = (RECT*)l;
                SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                requestRender();
                return 0;
            }
            case WM_VSCROLL: {
                SCROLLINFO si{sizeof(si), SIF_ALL};
                GetScrollInfo(h, SB_VERT, &si);
                int pos = scrollY;
                switch (LOWORD(w)) {
                    case SB_LINEUP:
                        pos -= 30;
                        break;
                    case SB_LINEDOWN:
                        pos += 30;
                        break;
                    case SB_PAGEUP:
                        pos -= (int)si.nPage;
                        break;
                    case SB_PAGEDOWN:
                        pos += (int)si.nPage;
                        break;
                    case SB_THUMBTRACK:
                        pos = si.nTrackPos;
                        break;
                }
                scrollY = std::clamp(pos, 0, std::max(0, si.nMax - (int)si.nPage + 1));
                requestRender();
                return 0;
            }
            case WM_MOUSEWHEEL: {
                SCROLLINFO si{sizeof(si), SIF_ALL};
                GetScrollInfo(h, SB_VERT, &si);
                scrollY = std::clamp(scrollY - (GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA) * 80, 0,
                                     std::max(0, si.nMax - (int)si.nPage + 1));
                requestRender();
                return 0;
            }
            case WM_SETTINGCHANGE:
                if (config.theme == 0 && !busy)
                    requestRender();
                return 0;
            case WM_DEVICECHANGE:
                if (!uiTestDir.empty())
                    return 0;
                if (w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE || w == DBT_DEVNODES_CHANGED)
                    SetTimer(h, 1, 800, nullptr);
                return 0;
            case WM_TIMER:
                if (w == 3) {
                    KillTimer(h, 3);
                    if (renderPending)
                        PostMessageW(h, RENDER_MSG, 0, 0);
                }
                if (w == 1) {
                    KillTimer(h, 1);
                    if (!busy && page <= 5)
                        populateDisks(true);
                }
                if (w == 2) {
                    KillTimer(h, 2);
                    if (!busy && devices.empty())
                        populateDisks(true);
                }
                return 0;
            case WM_ERASEBKGND: {
                RECT r;
                GetClientRect(h, &r);
                FillRect((HDC)w, &r, bgBrush);
                return 1;
            }
            case WM_PAINT: {
                PAINTSTRUCT ps;
                HDC dc = BeginPaint(h, &ps);
                paintWindow(h, dc);
                EndPaint(h, &ps);
                return 0;
            }
            case WM_PRINTCLIENT:
                paintWindow(h, (HDC)w);
                return 0;
            case WM_DRAWITEM: {
                auto d = (DRAWITEMSTRUCT*)l;
                if (d->CtlID == MAP)
                    drawMap(d);
                else
                    drawButton(d);
                return TRUE;
            }
            case WM_MEASUREITEM:
                ((MEASUREITEMSTRUCT*)l)->itemHeight = sc(24);
                return TRUE;
            case WM_CTLCOLORSTATIC:
            case WM_CTLCOLOREDIT:
            case WM_CTLCOLORLISTBOX:
            case WM_CTLCOLORBTN:
                return colours(m, w, l);
            case WM_COMMAND: {
                if (building)
                    return 0;
                int id = LOWORD(w), code = HIWORD(w);
                if (code == BN_CLICKED && GetPropW((HWND)l, L"CheckControl"))
                    check(id, !checked(id));
                if (id >= NAV && id < NAV + 8 && !busy) {
                    page = id - NAV;
                    scopeIndex = 0;
                    lastStatus.clear();
                    requestRender();
                    return 0;
                }
                if (page == 6)
                    settingsChanged(id, code);
                if (id == SOURCE && code == CBN_SELCHANGE) {
                    scopeIndex = 0;
                    updateDisk();
                }
                if (id == SCOPE && code == CBN_SELCHANGE)
                    scopeIndex = selection(SCOPE);
                if (id == REFRESH)
                    populateDisks(true);
                if (id == FORMAT && code == CBN_SELCHANGE) {
                    formatIndex = selection(FORMAT);
                    requestRender();
                }
                if (id == LEVEL && code == CBN_SELCHANGE) {
                    config.level = selection(LEVEL);
                    saveConfig();
                }
                if (id == BROWSE) {
                    const wchar_t* ext[] = {L".img", L".img.gz", L".img.zst", L".sbu", L".sbu", L".iso"};
                    auto p =
                        chooseFile(h, page == 0,
                                   page == 0 ? config.dir + L"\\usb-backup" + ext[formatIndex] : field(PATH));
                    if (!p.empty())
                        SetDlgItemTextW(h, PATH, p.c_str());
                }
                if (id == ISO_OPTIONS)
                    isoOptions();
                if (id == START && !busy)
                    startOperation();
                if (id == PAUSE && busy) {
                    control->pause = !control->pause.load();
                    SetDlgItemTextW(h, PAUSE, tr(control->pause ? L"continue" : L"pause").c_str());
                }
                if (id == CANCEL && busy) {
                    if ((page != 1 && page != 2) ||
                        MessageBoxW(h, tr(L"cancel_warning").c_str(), L"SoftBlog USB Image",
                                    MB_YESNO | MB_ICONWARNING) == IDYES)
                        control->cancel = true;
                }
                if (id == ADMIN && !busy) {
                    if (MessageBoxW(h, tr(L"admin_hint").c_str(), L"SoftBlog USB Image",
                                    MB_OKCANCEL | MB_ICONINFORMATION) == IDOK) {
                        saveConfig();
                        std::vector<wchar_t> exe(32768);
                        GetModuleFileNameW(nullptr, exe.data(), (DWORD)exe.size());
                        auto result = (INT_PTR)ShellExecuteW(h, L"runas", exe.data(), nullptr,
                                                             exeDir().c_str(), SW_SHOWNORMAL);
                        require(result > 32, L"Administrator restart was cancelled or failed");
                        DestroyWindow(h);
                    }
                }
                if (id == DEFAULT_DIR_BROWSE) {
                    auto p = chooseFolder(h);
                    if (!p.empty()) {
                        config.dir = p;
                        saveConfig();
                        SetDlgItemTextW(h, DEFAULT_DIR, p.c_str());
                    }
                }
                if (id == DEFAULTS) {
                    auto keep = config.path;
                    config = Config{};
                    config.path = keep;
                    config.lang = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN ? L"ru" : L"en";
                    config.dir = exeDir();
                    formatIndex = 0;
                    saveConfig();
                    loadLocale();
                    requestRender();
                }
                if (id == LOG_VIEW)
                    logDialog();
                if (id == WEBSITE)
                    ShellExecuteW(h, L"open", L"https://blog.softblog.fun/", nullptr, nullptr, SW_SHOWNORMAL);
                if (id == GITHUB)
                    ShellExecuteW(h, L"open", L"https://github.com/saskozp/SoftBlogUSBImage", nullptr,
                                  nullptr, SW_SHOWNORMAL);
                if (id == HELP)
                    ShellExecuteW(h, L"open",
                                  (exeDir() + (ru() ? L"USER_GUIDE_RU.txt" : L"USER_GUIDE_EN.txt")).c_str(),
                                  nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            case PROGRESS_MSG: {
                std::unique_ptr<Progress> p((Progress*)l);
                int percent =
                    p->total ? (int)std::min<u64>(100, (u64)((long double)p->done / p->total * 100)) : 0;
                SendDlgItemMessageW(h, PROGRESS, PBM_SETPOS, percent, 0);
                auto stage = tr(L"stage_" + p->stage);
                if (stage.rfind(L"stage_", 0) == 0)
                    stage = p->stage;
                std::wstring s = stage + L"  " + std::to_wstring(percent) + L"%\r\n" +
                                 tr(L"status_progress") + L": " + bytes(p->done, ru()) + L" / " +
                                 bytes(p->total, ru()) + L"   |   " + tr(L"status_current") + L": " +
                                 bytes((u64)p->current, ru()) + L"/s   |   " + tr(L"status_speed") + L": " +
                                 bytes((u64)p->rate, ru()) + L"/s\r\n" + tr(L"status_elapsed") + L": " +
                                 std::to_wstring((u64)p->elapsed) + L" s   |   " + tr(L"status_remaining") +
                                 L": " +
                                 (p->rate > 0 && p->total >= p->done
                                      ? std::to_wstring((u64)((p->total - p->done) / p->rate))
                                      : L"?") +
                                 L" s   |   " + tr(L"status_errors") + L": " + std::to_wstring(p->errors) +
                                 L"   |   " + tr(L"status_output") + L": " + bytes(p->output, ru());
                lastStatus = s;
                SetDlgItemTextW(h, STATUS, s.c_str());
                return 0;
            }
            case DONE_MSG: {
                std::unique_ptr<Done> d((Done*)l);
                if (worker.joinable())
                    worker.join();
                setBusy(false);
                if (closing) {
                    DestroyWindow(h);
                    return 0;
                }
                if (d->ok) {
                    lastStatus = tr(L"completed") + L". " + tr(L"result_" + d->text);
                    if (lastStatus.find(L"result_") != lastStatus.npos)
                        lastStatus = d->text;
                    if (d->result.bad)
                        lastStatus = tr(L"incomplete");
                    if (!d->result.digest.empty())
                        lastStatus += L"\r\n" + config.hash + L": " + d->result.digest;
                    SendDlgItemMessageW(h, PROGRESS, PBM_SETPOS, 100, 0);
                    if (config.sound)
                        MessageBeep(d->result.bad ? MB_ICONWARNING : MB_OK);
                    if (page == 4) {
                        auto path = field(PATH);
                        infoDialog(tr(L"image_details"), d->text);
                        try {
                            auto reader = pendingReader;
                            auto info = pendingInfo;
                            bool supported = false;
                            for (auto& p : info.parts)
                                if (p.fs == L"FAT16" || p.fs == L"FAT32" || p.fs == L"ISO9660")
                                    supported = true;
                            if (supported)
                                browserDialog(reader, info);
                            pendingReader.reset();
                        } catch (const Error& e) {
                            MessageBoxW(h, e.wide.c_str(), tr(L"error").c_str(), MB_ICONERROR);
                        }
                    }
                } else {
                    lastStatus =
                        d->text == L"CANCELLED" ? tr(L"cancelled") : tr(L"failed") + L"\r\n" + d->text;
                    if (d->text != L"CANCELLED")
                        MessageBoxW(h, (tr(L"error") + L"\r\n\r\n" + d->text).c_str(), L"SoftBlog USB Image",
                                    MB_ICONERROR);
                }
                SetDlgItemTextW(h, STATUS, lastStatus.c_str());
                return 0;
            }
            case WM_CLOSE:
                if (busy) {
                    if (MessageBoxW(h, tr(L"close_warning").c_str(), L"SoftBlog USB Image",
                                    MB_YESNO | MB_ICONWARNING) == IDYES) {
                        closing = true;
                        control->cancel = true;
                    }
                    return 0;
                }
                saveConfig();
                DestroyWindow(h);
                return 0;
            case WM_DESTROY:
                PostQuitMessage(0);
                return 0;
        }
    } catch (const Error& e) {
        if (!uiTestDir.empty()) {
            testDispatchError = e.wide;
            return 0;
        }
        MessageBoxW(h, (tr(L"error") + L"\r\n\r\n" + e.wide).c_str(), L"SoftBlog USB Image", MB_ICONERROR);
    } catch (const std::exception& e) {
        if (!uiTestDir.empty()) {
            testDispatchError = wide(e.what());
            return 0;
        }
        MessageBoxW(h, wide(e.what()).c_str(), L"SoftBlog USB Image", MB_ICONERROR);
    }
    return DefWindowProcW(h, m, w, l);
}
void captureOwnWindow(HWND h, const std::wstring& path) {
    RECT r;
    GetClientRect(h, &r);
    HDC src = GetDC(h), dc = CreateCompatibleDC(src);
    HBITMAP bitmap = CreateCompatibleBitmap(src, r.right, r.bottom);
    auto old = SelectObject(dc, bitmap);
    SendMessageW(h, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT | PRF_ERASEBKGND);
    for (HWND child = GetWindow(h, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE))
            continue;
        RECT childRect;
        GetWindowRect(child, &childRect);
        MapWindowPoints(HWND_DESKTOP, h, (POINT*)&childRect, 2);
        int saved = SaveDC(dc);
        SetViewportOrgEx(dc, childRect.left, childRect.top, nullptr);
        SendMessageW(child, WM_PRINT, (WPARAM)dc, PRF_CLIENT | PRF_NONCLIENT | PRF_CHILDREN | PRF_ERASEBKGND);
        RestoreDC(dc, saved);
    }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = r.right;
    bi.bmiHeader.biHeight = r.bottom;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    std::vector<u8> pixels((size_t)r.right * r.bottom * 4);
    SelectObject(dc, old);
    require(GetDIBits(dc, bitmap, 0, r.bottom, pixels.data(), &bi, DIB_RGB_COLORS) != 0,
            L"UI screenshot failed");
    std::set<u32> colours;
    for (size_t i = 0; i + 4 <= pixels.size(); i += 4)
        colours.insert(le32(pixels.data() + i) & 0xffffff);
    require(colours.size() > 16, L"UI rendering is blank");
    BITMAPFILEHEADER fh{};
    fh.bfType = 0x4d42;
    fh.bfOffBits = sizeof(fh) + sizeof(BITMAPINFOHEADER);
    fh.bfSize = fh.bfOffBits + (DWORD)pixels.size();
    {
        File f(path, true, true);
        f.write(0, &fh, sizeof(fh));
        f.write(sizeof(fh), &bi.bmiHeader, sizeof(BITMAPINFOHEADER));
        f.write(fh.bfOffBits, pixels.data(), (u32)pixels.size());
    }
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(h, src);
}
void uiRegressionTests(HWND h, std::wstring& report) {
    auto pumpRenders = [&]() {
        MSG msg;
        while (PeekMessageW(&msg, h, RENDER_MSG, RENDER_MSG, PM_REMOVE))
            DispatchMessageW(&msg);
        require(testDispatchError.empty(), L"UI notification failed: " + testDispatchError);
    };
    saveText(uiTestDir + L"\\ui-progress.txt", L"Start UI regression\n");
    pumpRenders();
    page = 5;
    render();
    HWND selector = GetDlgItem(h, SOURCE);
    saveText(uiTestDir + L"\\ui-progress.txt", L"Start device changes\n", true);
    for (int i = 0; i < 512; ++i) {
        if (i % 64 == 0)
            saveText(uiTestDir + L"\\ui-progress.txt", L"Device change " + std::to_wstring(i) + L"\n", true);
        int expected = i % 2 ? 0 : 1;
        SendMessageW(selector, WM_KEYDOWN, expected ? VK_DOWN : VK_UP, 0);
        require(testDispatchError.empty(), L"Device selection failed: " + testDispatchError);
        require(IsWindow(selector) && GetDlgItem(h, SOURCE) == selector,
                L"Device selector was destroyed during its own notification");
        require(selection(SOURCE) == expected, L"Native device selection did not change");
        require(field(INFO).find(devices[expected].serial) != std::wstring::npos,
                L"Device summary did not update");
        require(field(DEVICE_DETAILS).find(devices[expected].parts.front().fs) != std::wstring::npos,
                L"Partition information did not update");
    }
    report += L"Device information: 512 native selection changes without replacing the selector PASS\r\n";

    saveText(uiTestDir + L"\\ui-progress.txt", L"Devices passed. Start format switch\n", true);
    page = 0;
    formatIndex = 0;
    render();
    HWND format = GetDlgItem(h, FORMAT);
    SendMessageW(format, WM_KEYDOWN, VK_DOWN, 0);
    require(IsWindow(format) && renderPending && formatIndex == 1,
            L"Format selector was rebuilt inside its notification");
    pumpRenders();
    require(selection(FORMAT) == 1, L"Deferred format update failed");
    report += L"Deferred format selector update PASS\r\n";
    saveText(uiTestDir + L"\\ui-progress.txt", L"Format passed. Start settings switch\n", true);
    page = 6;
    render();
    for (int id : {LANG, THEME}) {
        HWND selector = GetDlgItem(h, id);
        int old = selection(id);
        SendMessageW(selector, WM_KEYDOWN, old ? VK_UP : VK_DOWN, 0);
        require(IsWindow(selector) && renderPending, L"Settings selector was destroyed inline");
        pumpRenders();
        require(selection(id) != old, L"Deferred language/theme switch failed");
    }
    report += L"Deferred language and theme updates PASS\r\n";

    page = 0;
    config.dir = exeDir();
    const wchar_t* extensions[] = {L".img", L".img.gz", L".img.zst", L".sbu", L".sbu", L".iso"};
    saveText(uiTestDir + L"\\ui-progress.txt", L"Settings passed. Start dialogs\n", true);
    for (int f = 0; f < 6; ++f) {
        saveText(uiTestDir + L"\\ui-progress.txt", L"Dialog " + std::to_wstring(f) + L"\n", true);
        formatIndex = f;
        render();
        int opened = testDialogsOpened;
        testFileDialogs = true;
        SendMessageW(h, WM_COMMAND, MAKEWPARAM(BROWSE, BN_CLICKED), (LPARAM)GetDlgItem(h, BROWSE));
        testFileDialogs = false;
        require(testDispatchError.empty(), L"Save dialog failed: " + testDispatchError);
        require(testDialogsOpened == opened + 1, L"Native save dialog did not open");
        require(testDialogName == L"usb-backup" + std::wstring(extensions[f]),
                L"Save dialog initial filename contains a directory");
        require(testDialogName.find_first_of(L"\\/") == std::wstring::npos,
                L"Save dialog initial filename is not a leaf name");
    }
    report += L"Native Save As dialog opened and cancelled for all six image formats PASS\r\n";
    config.dir = exeDir() + L"does-not-exist\\";
    int opened = testDialogsOpened;
    testFileDialogs = true;
    auto result = chooseFile(h, true, config.dir + L"\\usb-backup.img");
    testFileDialogs = false;
    require(result.empty() && testDialogsOpened == opened + 1,
            L"Save dialog did not recover from a missing default folder");
    require(testDialogDirectory == exeDir(), L"Missing-folder fallback is incorrect");
    report += L"Native Save As dialog with missing default folder PASS\r\n";
    formatIndex = config.format;
    config.dir = L"C:\\Images";
}
int uiSelftest(HWND h) {
    try {
        KillTimer(h, 2);
        Disk demo;
        demo.number = 100;
        demo.size = 32ull * 1024 * 1024 * 1024;
        demo.model = L"Test USB (demo)";
        demo.vendor = L"SoftBlog";
        demo.serial = L"DEMO-0001";
        demo.letters = L"I:\\";
        demo.table = L"GPT";
        demo.logical = 512;
        demo.physical = 4096;
        demo.usb = true;
        demo.protectedDisk = false;
        demo.protectionKnown = true;
        Partition part;
        part.number = 1;
        part.offset = 1024 * 1024;
        part.length = demo.size - part.offset;
        part.fs = L"FAT32";
        part.label = L"TEST USB";
        part.letter = L"I:\\";
        part.free = 20ull * 1024 * 1024 * 1024;
        demo.parts = {part};
        Disk second = demo;
        second.number = 101;
        second.serial = L"DEMO-0002";
        second.model = L"Second test USB (demo)";
        second.parts.front().fs = L"NTFS";
        devices = {demo, second};
        config.dir = L"C:\\Images";
        CreateDirectoryW(uiTestDir.c_str(), nullptr);
        std::wstring report;
        uiRegressionTests(h, report);
        int count = 0;
        for (auto lang : {L"ru", L"en"})
            for (int theme : {1, 2})
                for (int p = 0; p < 8; p++) {
                    config.lang = lang;
                    config.theme = theme;
                    page = p;
                    loadLocale();
                    render();
                    UpdateWindow(h);
                    require(text(GetDlgItem(h, NAV + p)) == tr(navKeys[p]), L"UI translation not applied");
                    require(GetDlgItem(h, ADMIN) != nullptr, L"Admin control missing");
                    if (p == 0) {
                        check(RESCUE, false);
                        SendMessageW(h, WM_COMMAND, MAKEWPARAM(RESCUE, BN_CLICKED),
                                     (LPARAM)GetDlgItem(h, RESCUE));
                        require(checked(RESCUE), L"Checkbox did not toggle");
                        render();
                        require(checked(RESCUE), L"Checkbox state lost during redraw");
                        check(RESCUE, false);
                    }
                    if (p <= 4) {
                        RECT a, b;
                        GetWindowRect(GetDlgItem(h, START), &a);
                        GetWindowRect(GetDlgItem(h, p == 0   ? RESUME
                                                    : p == 2 ? COMPACT
                                                    : p == 3 ? COMPARE
                                                             : PATH),
                                      &b);
                        require(a.top >= b.bottom, L"UI action overlaps form fields");
                    }
                    auto name = std::wstring(lang) + L"-" + (theme == 2 ? L"dark" : L"light") + L"-" +
                                std::to_wstring(p);
                    captureOwnWindow(h, uiTestDir + L"\\" + name + L".bmp");
                    report += name + L" PASS\r\n";
                    count++;
                }
        saveText(uiTestDir + L"\\ui-results.txt",
                 report + L"Snapshots: " + std::to_wstring(count) + L"\r\nDPI: " + std::to_wstring(dpi));
        DestroyWindow(h);
        return 0;
    } catch (const Error& e) {
        saveText(uiTestDir + L"\\ui-error.txt", e.wide);
        DestroyWindow(h);
        return 1;
    }
}
} // namespace
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    int count = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::wstring> a;
    for (int i = 0; i < count; i++)
        a.emplace_back(argv[i]);
    LocalFree(argv);
    bool test = count >= 3 && a[1] == L"--ui-selftest";
    if (count > 1 && !test)
        return usb::cli(a);
    if (test) {
        std::vector<wchar_t> full(32768);
        DWORD n = GetFullPathNameW(a[2].c_str(), (DWORD)full.size(), full.data(), nullptr);
        if (!n || n >= full.size())
            return 1;
        uiTestDir.assign(full.data(), n);
    }
    inst = instance;
    auto user = GetModuleHandleW(L"user32.dll");
    using DpiFn = BOOL(WINAPI*)(HANDLE);
    auto set = (DpiFn)GetProcAddress(user, "SetProcessDpiAwarenessContext");
    if (set)
        set((HANDLE)-4);
    else
        SetProcessDPIAware();
    HDC dc = GetDC(nullptr);
    dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(nullptr, dc);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_WIN95_CLASSES | ICC_PROGRESS_CLASS | ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&cc);
    loadConfig();
    loadLocale();
    palette();
    fonts();
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = inst;
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"SoftBlogUSBImage";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = ModalProc;
    wc.lpszClassName = L"SoftBlogUSBModal";
    RegisterClassExW(&wc);
    int width = sc(config.width), height = sc(config.height);
    RECT desktop{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &desktop, 0);
    width = std::min<int>(width, desktop.right - desktop.left);
    height = std::min<int>(height, desktop.bottom - desktop.top);
    int x = config.x, y = config.y;
    if (x == CW_USEDEFAULT || y == CW_USEDEFAULT || x + width < desktop.left || x > desktop.right ||
        y < desktop.top || y > desktop.bottom) {
        x = desktop.left + (desktop.right - desktop.left - width) / 2;
        y = desktop.top + (desktop.bottom - desktop.top - height) / 2;
    }
    HWND h = CreateWindowExW(0, L"SoftBlogUSBImage", L"SoftBlog USB Image",
                             WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VSCROLL, x, y, width, height, nullptr,
                             nullptr, inst, nullptr);
    if (!h)
        return 1;
    if (test) {
        SetWindowLongPtrW(h, GWL_EXSTYLE,
                          GetWindowLongPtrW(h, GWL_EXSTYLE) | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
        SetWindowPos(h, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(h, SW_SHOWNOACTIVATE);
        int result = uiSelftest(h);
        CoUninitialize();
        return result;
    }
    ShowWindow(h, show);
    UpdateWindow(h);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(h, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (worker.joinable())
        worker.join();
    CoUninitialize();
    return (int)msg.wParam;
}
