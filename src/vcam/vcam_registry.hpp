#pragma once
// LanVid Virtual Camera — Zero-UAC Dynamic Device Registration & FriendlyName Manager (Slots 1..9)

#include <cstdint>
#include <string>

namespace lvm::vcam {

// Formats human-readable OS device name shown in OBS Studio ("Пристрій захоплення відео"), Zoom, Teams, Chrome:
// e.g. "LanVid Cam 1 (Pixel 8 Pro)" when camera_name is known, or "LanVid Cam 1" when generic.
std::string format_virtual_camera_friendly_name(uint32_t slot_idx_zero_based,
                                                const std::string& camera_name = "");

// Returns true if `LanVidVirtualCam.dll` is present next to `LanVidMonitor.exe` (Windows x64).
bool is_virtual_camera_driver_available();

// Ensures all 9 COM InprocServer32 keys in HKCU\Software\Classes\CLSID point to `<exe_dir>\LanVidVirtualCam.dll`
// (zero UAC prompts; portable & installed builds both work out of the box).
bool ensure_vcam_com_server_registered(const std::string& explicit_dll_path = "");

// Dynamically adds or removes Virtual Camera `slot_idx_zero_based` (`0..8` -> Cam `1..9`) from the Windows
// DirectShow `CLSID_VideoInputDeviceCategory` device list (`HKCU\Software\Classes`), updating its FriendlyName
// without requiring Administrator privileges.
bool set_virtual_camera_slot_registered(uint32_t slot_idx_zero_based,
                                        bool enabled,
                                        const std::string& camera_name = "");

// Queries whether Virtual Camera `slot_idx_zero_based` is currently registered in `CLSID_VideoInputDeviceCategory`.
bool is_virtual_camera_slot_registered(uint32_t slot_idx_zero_based,
                                        std::string* out_friendly_name = nullptr);

// Unregisters all 9 Virtual Camera category instances from the current user's DirectShow device list.
void unregister_all_virtual_camera_instances();

}  // namespace lvm::vcam
