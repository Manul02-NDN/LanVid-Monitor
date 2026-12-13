#pragma once
// LanVid Virtual Camera — Deterministic COM CLSIDs (Slots 1..9) & DirectShow REGFILTER2 Binary Descriptor

#include <array>
#include <cstdint>
#include <cstdio>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <guiddef.h>
#endif

#include "vcam/vcam_color.hpp"

namespace lvm::vcam {

#if defined(_WIN32)

// Standard DirectShow Video Capture Device Category: {860BB310-5D01-11d0-BD3B-00A0C911CE86}
inline constexpr GUID kGuidVideoInputDeviceCategory = {
    0x860bb310, 0x5d01, 0x11d0, {0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86}};

inline constexpr const wchar_t* kVideoInputCategoryClsidStr =
    L"{860BB310-5D01-11d0-BD3B-00A0C911CE86}";

// 9 deterministic CLSIDs for LanVid Virtual Camera 1..9:
//   {B4C8E310-7A2D-4F91-9E52-3D6A1C8F4B01} .. {B4C8E310-7A2D-4F91-9E52-3D6A1C8F4B09}
inline constexpr GUID slot_clsid(uint32_t slot_idx_zero_based) noexcept {
    const uint8_t last_byte = static_cast<uint8_t>(0x01u + (slot_idx_zero_based % kMaxVirtualCameras));
    return GUID{0xb4c8e310, 0x7a2d, 0x4f91, {0x9e, 0x52, 0x3d, 0x6a, 0x1c, 0x8f, 0x4b, last_byte}};
}

inline void slot_clsid_wstring(uint32_t slot_idx_zero_based, wchar_t out[48]) noexcept {
    const unsigned b = unsigned(0x01u + (slot_idx_zero_based % kMaxVirtualCameras));
    std::swprintf(out, 48, L"{B4C8E310-7A2D-4F91-9E52-3D6A1C8F4B%02X}", b);
}

inline int match_slot_clsid(const GUID& clsid) noexcept {
    for (uint32_t i = 0; i < kMaxVirtualCameras; ++i) {
        if (IsEqualGUID(clsid, slot_clsid(i)) != 0) return static_cast<int>(i);
    }
    return -1;
}

// Exact 88-byte serialized REGFILTER2 (version 2) binary blob expected by Windows `devenum.dll`
// (`ICreateDevEnum::CreateClassEnumerator(CLSID_VideoInputDeviceCategory)`):
//   - dwVersion = 2
//   - dwMerit   = MERIT_DO_NOT_USE (0x00200000, standard for hardware/virtual capture sources)
//   - 1 Output Capture Pin ('0pi3', REG_PINFLAG_B_OUTPUT = 0x08)
//   - 1 Primary MediaType ('0ty3', MEDIATYPE_Video = 'vids', MEDIASUBTYPE_NV12 = 'NV12')
inline constexpr std::array<uint8_t, 88> kDirectShowCaptureFilterData = {
    0x02, 0x00, 0x00, 0x00,  // dwVersion = 2
    0x00, 0x00, 0x20, 0x00,  // dwMerit   = MERIT_DO_NOT_USE
    0x01, 0x00, 0x00, 0x00,  // cPins     = 1
    0x00, 0x00, 0x00, 0x00,  // reserved
    // Pin 0 header (24 bytes)
    0x30, 0x70, 0x69, 0x33,  // signature '0pi3'
    0x08, 0x00, 0x00, 0x00,  // dwFlags = REG_PINFLAG_B_OUTPUT
    0x00, 0x00, 0x00, 0x00,  // cInstances = 0
    0x01, 0x00, 0x00, 0x00,  // nMediaTypes = 1
    0x00, 0x00, 0x00, 0x00,  // nMediums = 0
    0x00, 0x00, 0x00, 0x00,  // clsPinCategory offset = 0
    // MediaType 0 entry (16 bytes)
    0x30, 0x74, 0x79, 0x33,  // signature '0ty3'
    0x00, 0x00, 0x00, 0x00,  // dwFlags = 0
    0x38, 0x00, 0x00, 0x00,  // clsMajorType offset = 56
    0x48, 0x00, 0x00, 0x00,  // clsMinorType offset = 72
    // Offset 56: MEDIATYPE_Video {73646976-0000-0010-8000-00AA00389B71}
    0x76, 0x69, 0x64, 0x73, 0x00, 0x00, 0x10, 0x00,
    0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71,
    // Offset 72: MEDIASUBTYPE_NV12 {3231564E-0000-0010-8000-00AA00389B71}
    0x4E, 0x56, 0x31, 0x32, 0x00, 0x00, 0x10, 0x00,
    0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71,
};

#endif  // defined(_WIN32)

}  // namespace lvm::vcam
