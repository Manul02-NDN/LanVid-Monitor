#pragma once
/*
 * LanVid Monitor Backend — Export Macros & ABI Version Control
 * Cross-platform C99/C11 public ABI for macOS, Windows, and Linux.
 */

#include <stdint.h>

#define LVM_VERSION_MAJOR 1
#define LVM_VERSION_MINOR 0
#define LVM_VERSION_PATCH 0
#define LVM_VERSION_STRING "1.0.0"
#define LVM_ABI_VERSION 1

#if defined(_WIN32)
#  if defined(LVM_BUILD_SHARED)
#    define LVM_API __declspec(dllexport)
#  elif defined(LVM_USE_SHARED)
#    define LVM_API __declspec(dllimport)
#  else
#    define LVM_API
#  endif
#else
#  if defined(LVM_BUILD_SHARED) || defined(__GNUC__) || defined(__clang__)
#    define LVM_API __attribute__((visibility("default")))
#  else
#    define LVM_API
#  endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

LVM_API const char* lvm_get_version_string(void);
LVM_API uint32_t lvm_get_version_number(void);
LVM_API int lvm_check_abi_compatibility(int header_major, int header_minor);

#ifdef __cplusplus
}
#endif
