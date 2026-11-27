# Finds installed LanVidSDK (v3.0.0 LanVidSDK::Video or v2.7.0 LanVidSDK::Core)
# across macOS, Windows, and Linux and exposes a unified alias: LanVidMonitor::LanVidSDK

set(LANVID_SDK_DIR "" CACHE PATH "Optional root prefix of LanVidSDK installation")

set(_LVM_SDK_HINTS)
if(LANVID_SDK_DIR)
  list(APPEND _LVM_SDK_HINTS "${LANVID_SDK_DIR}")
endif()
if(DEFINED ENV{LANVID_SDK_DIR} AND NOT "$ENV{LANVID_SDK_DIR}" STREQUAL "")
  list(APPEND _LVM_SDK_HINTS "$ENV{LANVID_SDK_DIR}")
endif()
if(EXISTS "${CMAKE_BINARY_DIR}/_sdk")
  list(APPEND _LVM_SDK_HINTS "${CMAKE_BINARY_DIR}/_sdk")
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/build/_sdk")
  list(APPEND _LVM_SDK_HINTS "${CMAKE_SOURCE_DIR}/build/_sdk")
endif()

if(APPLE)
  list(APPEND _LVM_SDK_HINTS
    "$ENV{HOME}/LanVid/lanvid/dist/LanVidSDK-v3.1.0"
    "$ENV{HOME}/LanVid/lanvid/dist/LanVidCrossLinkSDK-v3.1.0"
    "$ENV{HOME}/LanVid/lanvid/dist/LanVidSDK-v3.0.0"
    "$ENV{HOME}/LanVid/lanvid/dist/LanVidCrossLinkSDK-v3.0.0"
    "/usr/local/LanVidSDK"
    "/usr/local"
    "/opt/homebrew"
  )
elseif(WIN32)
  list(APPEND _LVM_SDK_HINTS
    "$ENV{USERPROFILE}/LanVid/lanvid/dist/LanVidSDK-v3.1.0"
    "$ENV{USERPROFILE}/LanVid/lanvid/dist/LanVidSDK-v3.0.0"
    "C:/Program Files/LanVidSDK"
    "C:/LanVidSDK"
  )
else()
  list(APPEND _LVM_SDK_HINTS
    "$ENV{HOME}/LanVid/lanvid/dist/LanVidSDK-v3.1.0"
    "$ENV{HOME}/LanVid/lanvid/dist/LanVidSDK-v3.0.0"
    "/usr/local/LanVidSDK"
    "/usr/local"
    "/opt/LanVidSDK"
  )
endif()

# 1. Standard CMake package config lookup
find_package(LanVidSDK QUIET CONFIG
  HINTS ${_LVM_SDK_HINTS}
  PATH_SUFFIXES "" lib/cmake/LanVidSDK lib64/cmake/LanVidSDK
)

set(LVM_LANVID_TARGET "")
set(LVM_LANVID_RUNTIME_DIR "")

if(TARGET LanVidSDK::Video)
  set(LVM_LANVID_TARGET LanVidSDK::Video)
elseif(TARGET LanVidSDK::Core)
  set(LVM_LANVID_TARGET LanVidSDK::Core)
elseif(TARGET LanVidSDK::VideoStatic)
  set(LVM_LANVID_TARGET LanVidSDK::VideoStatic)
elseif(TARGET LanVidSDK::CoreStatic)
  set(LVM_LANVID_TARGET LanVidSDK::CoreStatic)
endif()

# 2. Fallback to pkg-config (Linux/macOS)
if(NOT LVM_LANVID_TARGET AND NOT WIN32)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(LANVID_PC QUIET IMPORTED_TARGET lanvid-sdk)
    if(LANVID_PC_FOUND)
      set(LVM_LANVID_TARGET PkgConfig::LANVID_PC)
      set(LVM_LANVID_RUNTIME_DIR "${LANVID_PC_LIBDIR}")
    endif()
  endif()
endif()

# 3. Manual library + header fallback in hint prefixes
if(NOT LVM_LANVID_TARGET)
  find_path(_LVM_LV_INC NAMES lanvid/lanvid_sdk.h HINTS ${_LVM_SDK_HINTS} PATH_SUFFIXES include)
  find_library(_LVM_LV_LIB NAMES lanvid_core lanvid_core_dll HINTS ${_LVM_SDK_HINTS} PATH_SUFFIXES lib lib64 bin)
  if(_LVM_LV_INC AND _LVM_LV_LIB)
    add_library(_lvm_lanvid_manual UNKNOWN IMPORTED)
    set_target_properties(_lvm_lanvid_manual PROPERTIES
      IMPORTED_LOCATION "${_LVM_LV_LIB}"
      INTERFACE_INCLUDE_DIRECTORIES "${_LVM_LV_INC}"
    )
    get_filename_component(LVM_LANVID_RUNTIME_DIR "${_LVM_LV_LIB}" DIRECTORY)
    set(LVM_LANVID_TARGET _lvm_lanvid_manual)
  endif()
endif()

if(NOT LVM_LANVID_TARGET)
  message(FATAL_ERROR
    "LanVidSDK not found. Install LanVidSDK or pass -DLANVID_SDK_DIR=/path/to/LanVidSDK "
    "or -DCMAKE_PREFIX_PATH=/path/to/LanVidSDK")
endif()

if(NOT LVM_LANVID_RUNTIME_DIR AND TARGET ${LVM_LANVID_TARGET})
  get_target_property(_lvm_imp_loc ${LVM_LANVID_TARGET} IMPORTED_LOCATION_RELEASE)
  if(NOT _lvm_imp_loc)
    get_target_property(_lvm_imp_loc ${LVM_LANVID_TARGET} IMPORTED_LOCATION)
  endif()
  if(NOT _lvm_imp_loc)
    get_target_property(_lvm_imp_loc ${LVM_LANVID_TARGET} IMPORTED_LOCATION_DEBUG)
  endif()
  if(_lvm_imp_loc)
    get_filename_component(LVM_LANVID_RUNTIME_DIR "${_lvm_imp_loc}" DIRECTORY)
  endif()
endif()

add_library(LanVidMonitor::LanVidSDK INTERFACE IMPORTED)
target_link_libraries(LanVidMonitor::LanVidSDK INTERFACE ${LVM_LANVID_TARGET})

message(STATUS "LanVidMonitor: using LanVidSDK target '${LVM_LANVID_TARGET}' (runtime dir: '${LVM_LANVID_RUNTIME_DIR}')")
