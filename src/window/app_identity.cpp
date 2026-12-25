#include "window/app_identity.h"

#include <appmodel.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <algorithm>

#include <propvarutil.h>
#include <initguid.h>  // the keys below are defined in this file
#include <propkey.h>

namespace mc {

using Microsoft::WRL::ComPtr;

namespace {

std::wstring packagedId(DWORD pid) {
    const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return {};
    wchar_t id[APPLICATION_USER_MODEL_ID_MAX_LENGTH];
    UINT32 n = UINT32(std::size(id));
    const bool ok = GetApplicationUserModelId(p, &n, id) == ERROR_SUCCESS;
    CloseHandle(p);
    return ok ? id : L"";
}

std::wstring text(IPropertyStore* store, REFPROPERTYKEY key) {
    PROPVARIANT v;
    PropVariantInit(&v);
    std::wstring s;
    if (SUCCEEDED(store->GetValue(key, &v)) && v.vt == VT_LPWSTR && v.pwszVal) s = v.pwszVal;
    PropVariantClear(&v);
    return s;
}

ComPtr<IShellItem> installed(const std::wstring& id) {
    ComPtr<IShellItem> item;
    if (!id.empty()) SHCreateItemFromParsingName((L"shell:AppsFolder\\" + id).c_str(), nullptr, IID_PPV_ARGS(&item));
    return item;
}

}  // namespace

std::wstring processPath(DWORD pid) {
    const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return {};
    wchar_t path[1024];
    DWORD n = DWORD(std::size(path));
    const bool ok = QueryFullProcessImageNameW(p, 0, path, &n) != FALSE;
    CloseHandle(p);
    return ok ? std::wstring(path, n) : std::wstring();
}

AppIdentity identifyWindow(HWND h) {
    AppIdentity a;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    a.exe = processPath(pid);
    if (a.exe.empty()) return a;
    ComPtr<IPropertyStore> store;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(h, IID_PPV_ARGS(&store)))) {
        a.id = text(store.Get(), PKEY_AppUserModel_ID);
        a.relaunch = text(store.Get(), PKEY_AppUserModel_RelaunchCommand);
    }
    if (a.id.find(L'!') == std::wstring::npos)
        if (std::wstring packaged = packagedId(pid); !packaged.empty()) a.id = std::move(packaged);
    return a;
}

std::wstring appName(const std::wstring& id, const std::wstring& exe) {
    PWSTR shown = nullptr;
    if (const auto item = installed(id); item && SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &shown))) {
        const std::wstring s = shown;
        CoTaskMemFree(shown);
        if (!s.empty()) return s;
    }
    wchar_t name[128];
    DWORD n = DWORD(std::size(name));
    if (SUCCEEDED(AssocQueryStringW(ASSOCF_INIT_BYEXENAME, ASSOCSTR_FRIENDLYAPPNAME, exe.c_str(), nullptr, name, &n)) && name[0]) return name;
    const std::wstring stem = PathFindFileNameW(exe.c_str());
    return stem.substr(0, stem.rfind(L'.'));
}

Pixels appIcon(const std::wstring& id, const std::wstring& exe, int size) {
    ComPtr<IShellItem> item = installed(id);
    if (!item) SHCreateItemFromParsingName(exe.c_str(), nullptr, IID_PPV_ARGS(&item));
    ComPtr<IShellItemImageFactory> image;
    HBITMAP bmp = nullptr;
    if (!item || FAILED(item.As(&image)) || FAILED(image->GetImage({size, size}, SIIGBF_ICONONLY, &bmp)) || !bmp) return {};
    return pixelsOf(bmp);
}

Pixels pixelsOf(HBITMAP bmp) {
    Pixels p;
    BITMAP b{};
    GetObjectW(bmp, sizeof b, &b);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), b.bmWidth, -b.bmHeight, 1, 32, BI_RGB};
    p.bgra.resize(std::size_t(b.bmWidth) * std::size_t(b.bmHeight) * 4);
    const HDC dc = GetDC(nullptr);
    const bool ok = GetDIBits(dc, bmp, 0, UINT(b.bmHeight), p.bgra.data(), &bi, DIB_RGB_COLORS) == b.bmHeight;
    ReleaseDC(nullptr, dc);
    DeleteObject(bmp);
    if (!ok) { p.bgra.clear(); return p; }
    p.w = b.bmWidth;
    p.h = b.bmHeight;
    // The shell hands out premultiplied, straight and alpha-less bitmaps, and does not say which.
    bool alpha = false, straight = false;
    for (std::size_t i = 0; i < p.bgra.size(); i += 4) {
        const BYTE* c = &p.bgra[i];
        alpha = alpha || c[3];
        straight = straight || std::max({c[0], c[1], c[2]}) > c[3];
    }
    for (std::size_t i = 0; i < p.bgra.size(); i += 4) {
        BYTE* c = &p.bgra[i];
        if (!alpha) c[3] = 255;
        else if (straight) for (int k = 0; k < 3; ++k) c[k] = BYTE(c[k] * c[3] / 255);
    }
    return p;
}

}  // namespace mc
