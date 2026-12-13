#include "vcam/vcam_registry.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>

#include "vcam/vcam_clsid.hpp"

namespace lvm::vcam {

std::string format_virtual_camera_friendly_name(uint32_t slot_idx_zero_based,
                                                const std::string& camera_name) {
    const unsigned num = unsigned((slot_idx_zero_based % kMaxVirtualCameras) + 1u);
    char buf[192]{};
    if (!camera_name.empty()) {
        std::snprintf(buf, sizeof(buf), "LanVid Cam %u (%s)", num, camera_name.c_str());
    } else {
        std::snprintf(buf, sizeof(buf), "LanVid Cam %u", num);
    }
    return std::string(buf);
}

#if defined(_WIN32)

namespace {

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring out(size_t(n - 1), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
    return out;
}

std::string wide_to_utf8(const wchar_t* ws) {
    if (!ws || !*ws) return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(size_t(n - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring resolve_default_vcam_dll_path() {
    wchar_t mod_path[MAX_PATH * 2]{};
    const DWORD len = ::GetModuleFileNameW(nullptr, mod_path, DWORD(MAX_PATH * 2));
    if (len == 0 || len >= DWORD(MAX_PATH * 2)) return {};
    std::error_code ec;
    const std::filesystem::path exe_dir = std::filesystem::path(mod_path).parent_path();
    const std::filesystem::path cand1   = exe_dir / L"LanVidVirtualCam.dll";
    if (std::filesystem::exists(cand1, ec)) return cand1.wstring();
    const std::filesystem::path cand2   = exe_dir.parent_path() / L"LanVidVirtualCam.dll";
    if (std::filesystem::exists(cand2, ec)) return cand2.wstring();
    const std::filesystem::path cand3   = exe_dir.parent_path().parent_path() / L"LanVidVirtualCam.dll";
    if (std::filesystem::exists(cand3, ec)) return cand3.wstring();
    return {};
}

bool set_reg_sz(HKEY key, const wchar_t* value_name, const std::wstring& val) {
    const DWORD cb = static_cast<DWORD>((val.size() + 1u) * sizeof(wchar_t));
    return ::RegSetValueExW(key, value_name, 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(val.c_str()), cb) == ERROR_SUCCESS;
}

}  // namespace

bool is_virtual_camera_driver_available() {
    return !resolve_default_vcam_dll_path().empty();
}

bool ensure_vcam_com_server_registered(const std::string& explicit_dll_path) {
    const std::wstring dll_w = explicit_dll_path.empty()
                                   ? resolve_default_vcam_dll_path()
                                   : utf8_to_wide(explicit_dll_path);
    if (dll_w.empty()) return false;

    bool all_ok = true;
    for (uint32_t i = 0; i < kMaxVirtualCameras; ++i) {
        wchar_t clsid_w[48]{};
        slot_clsid_wstring(i, clsid_w);

        wchar_t key_clsid[160]{};
        wchar_t key_inproc[192]{};
        std::swprintf(key_clsid, 160, L"Software\\Classes\\CLSID\\%ls", clsid_w);
        std::swprintf(key_inproc, 192, L"%ls\\InprocServer32", key_clsid);

        const std::wstring desc_w = utf8_to_wide(format_virtual_camera_friendly_name(i));
        HKEY hk = nullptr;
        if (::RegCreateKeyExW(HKEY_CURRENT_USER, key_clsid, 0, nullptr, 0,
                              KEY_WRITE, nullptr, &hk, nullptr) == ERROR_SUCCESS) {
            set_reg_sz(hk, nullptr, desc_w);
            ::RegCloseKey(hk);
        } else {
            all_ok = false;
        }

        if (::RegCreateKeyExW(HKEY_CURRENT_USER, key_inproc, 0, nullptr, 0,
                              KEY_WRITE, nullptr, &hk, nullptr) == ERROR_SUCCESS) {
            if (!set_reg_sz(hk, nullptr, dll_w)) all_ok = false;
            if (!set_reg_sz(hk, L"ThreadingModel", L"Both")) all_ok = false;
            ::RegCloseKey(hk);
        } else {
            all_ok = false;
        }
    }
    return all_ok;
}

bool set_virtual_camera_slot_registered(uint32_t slot_idx_zero_based,
                                        bool enabled,
                                        const std::string& camera_name) {
    if (slot_idx_zero_based >= kMaxVirtualCameras) return false;

    wchar_t clsid_w[48]{};
    slot_clsid_wstring(slot_idx_zero_based, clsid_w);

    wchar_t inst_path[220]{};
    std::swprintf(inst_path, 220,
                  L"Software\\Classes\\CLSID\\%ls\\Instance\\%ls",
                  kVideoInputCategoryClsidStr, clsid_w);

    if (!enabled) {
        const LSTATUS rc = ::RegDeleteTreeW(HKEY_CURRENT_USER, inst_path);
        // Also remove any legacy HKLM instance if running elevated so disable truly hides the device
        (void)::RegDeleteTreeW(HKEY_LOCAL_MACHINE, inst_path);
        return (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND);
    }

    // Make sure COM InprocServer32 points to our live DLL first
    (void)ensure_vcam_com_server_registered();

    const std::wstring friendly_w =
        utf8_to_wide(format_virtual_camera_friendly_name(slot_idx_zero_based, camera_name));
    wchar_t dev_path_w[64]{};
    std::swprintf(dev_path_w, 64, L"lanvid:vcam:%u", unsigned(slot_idx_zero_based + 1u));

    HKEY hk = nullptr;
    if (::RegCreateKeyExW(HKEY_CURRENT_USER, inst_path, 0, nullptr, 0,
                          KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS) {
        return false;
    }

    bool ok = true;
    ok = set_reg_sz(hk, L"FriendlyName", friendly_w) && ok;
    ok = set_reg_sz(hk, L"CLSID", clsid_w) && ok;
    ok = set_reg_sz(hk, L"DevicePath", dev_path_w) && ok;
    ok = (::RegSetValueExW(hk, L"FilterData", 0, REG_BINARY,
                           kDirectShowCaptureFilterData.data(),
                           static_cast<DWORD>(kDirectShowCaptureFilterData.size())) == ERROR_SUCCESS) && ok;
    ::RegCloseKey(hk);
    return ok;
}

bool is_virtual_camera_slot_registered(uint32_t slot_idx_zero_based,
                                       std::string* out_friendly_name) {
    if (slot_idx_zero_based >= kMaxVirtualCameras) return false;
    wchar_t clsid_w[48]{};
    slot_clsid_wstring(slot_idx_zero_based, clsid_w);

    wchar_t hklm_or_hkcr_path[220]{};
    std::swprintf(hklm_or_hkcr_path, 220,
                  L"CLSID\\%ls\\Instance\\%ls",
                  kVideoInputCategoryClsidStr, clsid_w);

    HKEY hk = nullptr;
    if (::RegOpenKeyExW(HKEY_CLASSES_ROOT, hklm_or_hkcr_path, 0, KEY_READ, &hk) != ERROR_SUCCESS) {
        return false;
    }
    if (out_friendly_name) {
        wchar_t fbuf[256]{};
        DWORD cb   = sizeof(fbuf);
        DWORD type = 0;
        if (::RegQueryValueExW(hk, L"FriendlyName", nullptr, &type,
                               reinterpret_cast<BYTE*>(fbuf), &cb) == ERROR_SUCCESS &&
            type == REG_SZ) {
            *out_friendly_name = wide_to_utf8(fbuf);
        }
    }
    ::RegCloseKey(hk);
    return true;
}

void unregister_all_virtual_camera_instances() {
    for (uint32_t i = 0; i < kMaxVirtualCameras; ++i) {
        (void)set_virtual_camera_slot_registered(i, false);
    }
}

#else  // !_WIN32

bool is_virtual_camera_driver_available() { return false; }
bool ensure_vcam_com_server_registered(const std::string&) { return false; }
bool set_virtual_camera_slot_registered(uint32_t, bool, const std::string&) { return false; }
bool is_virtual_camera_slot_registered(uint32_t, std::string*) { return false; }
void unregister_all_virtual_camera_instances() {}

#endif

}  // namespace lvm::vcam
