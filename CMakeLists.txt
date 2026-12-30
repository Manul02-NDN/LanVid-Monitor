cmake_minimum_required(VERSION 3.20)

project(LanVidMonitor
  VERSION 3.1.0
  DESCRIPTION "Cross-platform LanVid Monitor backend (macOS, Windows, Linux)"
  LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(LVM_BUILD_SHARED "Build shared library liblanvid_monitor_core" ON)
option(LVM_BUILD_CLI    "Build headless lanvid_monitor_cli tool" ON)
option(LVM_BUILD_UI     "Build native cross-platform LanVid Monitor desktop UI (SDL3 + Dear ImGui)" ON)
option(LVM_ENABLE_ULLC  "Link ULLC v12.2 Zero-Copy D3D11 GPU receiver on Windows" ON)
option(LVM_BUILD_TESTS  "Build unit and LanVid loopback integration tests" ON)
set(ULLC_CODEC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../ullc-codec" CACHE PATH "Path to ullc-codec repository")
option(LVM_ENABLE_ASAN  "Enable AddressSanitizer + UBSan (Clang/GCC)" OFF)
option(LVM_ENABLE_TSAN  "Enable ThreadSanitizer (Clang/GCC)" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(FindLanVidSDKFallback)
include(PlatformConfig)

set(LVM_CORE_SOURCES
  src/core/event_bus.cpp
  src/core/monitor_engine.cpp
  src/core/monitor_c_api.cpp
  src/config/config_store.cpp
  src/discovery/nic_manager.cpp
  src/discovery/lan_advertiser.cpp
  src/discovery/source_registry.cpp
  src/stream/frame_mailbox.cpp
  src/stream/playout_queue.cpp
  src/stream/signal_watchdog.cpp
  src/stream/direct_receiver_backend.cpp
  src/stream/multicam_selector_backend.cpp
  src/telemetry/stats_aggregator.cpp
  src/vcam/vcam_registry.cpp
)

if(APPLE)
  list(APPEND LVM_CORE_SOURCES
    src/discovery/mdns_advertiser_macos.cpp
    src/audio/audio_output_macos.cpp
  )
elseif(WIN32)
  list(APPEND LVM_CORE_SOURCES
    src/discovery/mdns_advertiser_win32.cpp
    src/audio/audio_output_win32.cpp
  )
else()
  list(APPEND LVM_CORE_SOURCES
    src/discovery/mdns_advertiser_linux.cpp
    src/audio/audio_output_linux.cpp
  )
endif()

# ---- Static core library (also used directly by unit tests for internal symbols) ----
add_library(lanvid_monitor_core_static STATIC ${LVM_CORE_SOURCES})
set_target_properties(lanvid_monitor_core_static PROPERTIES
  OUTPUT_NAME "lanvid_monitor_core_static"
  POSITION_INDEPENDENT_CODE ON
)
target_include_directories(lanvid_monitor_core_static
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../sdk-win64/include>
    $<INSTALL_INTERFACE:include>
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(lanvid_monitor_core_static
  PUBLIC
    LanVidMonitor::LanVidSDK
    Threads::Threads
  PRIVATE
    ${LVM_PLATFORM_LIBS}
)
if(WIN32)
  target_link_libraries(lanvid_monitor_core_static PUBLIC shell32 ole32 uuid)
endif()
lvm_configure_target(lanvid_monitor_core_static)

# ---- Shared C ABI library (for future frontends via C ABI / FFI) ----
if(LVM_BUILD_SHARED)
  add_library(lanvid_monitor_core SHARED ${LVM_CORE_SOURCES})
  set_target_properties(lanvid_monitor_core PROPERTIES
    OUTPUT_NAME "lanvid_monitor_core"
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
  )
  target_compile_definitions(lanvid_monitor_core PRIVATE LVM_BUILD_SHARED=1)
  if(WIN32)
    set_target_properties(lanvid_monitor_core PROPERTIES ARCHIVE_OUTPUT_NAME "lanvid_monitor_core_dll")
  endif()
  target_include_directories(lanvid_monitor_core
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../sdk-win64/include>
      $<INSTALL_INTERFACE:include>
    PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/src
  )
  target_link_libraries(lanvid_monitor_core
    PUBLIC
      LanVidMonitor::LanVidSDK
      Threads::Threads
    PRIVATE
      ${LVM_PLATFORM_LIBS}
  )
  if(WIN32)
    target_link_libraries(lanvid_monitor_core PUBLIC shell32 ole32 uuid)
  endif()
  lvm_configure_target(lanvid_monitor_core)
  lvm_apply_runtime_rpath(lanvid_monitor_core)
  lvm_copy_windows_runtime_dlls(lanvid_monitor_core)
endif()

# ---- Windows x64 Proprietary DirectShow Virtual Camera Driver (Slots 1..9) ----
if(WIN32)
  add_library(lanvid_virtual_cam SHARED
    src/vcam/win32/lanvid_vcam_dshow.cpp
    src/vcam/win32/lanvid_vcam.def
  )
  set_target_properties(lanvid_virtual_cam PROPERTIES
    OUTPUT_NAME "LanVidVirtualCam"
    PREFIX ""
  )
  target_include_directories(lanvid_virtual_cam PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
  )
  target_link_libraries(lanvid_virtual_cam PRIVATE
    ole32
    oleaut32
    strmiids
    uuid
    advapi32
  )
  lvm_configure_target(lanvid_virtual_cam)
endif()

# ---- Headless diagnostic & control CLI ----
if(LVM_BUILD_CLI)
  add_executable(lanvid_monitor_cli apps/monitor_cli/main.cpp)
  if(LVM_BUILD_SHARED)
    target_link_libraries(lanvid_monitor_cli PRIVATE lanvid_monitor_core)
    target_compile_definitions(lanvid_monitor_cli PRIVATE LVM_USE_SHARED=1)
  else()
    target_link_libraries(lanvid_monitor_cli PRIVATE lanvid_monitor_core_static)
  endif()
  lvm_configure_target(lanvid_monitor_cli)
  lvm_apply_runtime_rpath(lanvid_monitor_cli)
  lvm_copy_windows_runtime_dlls(lanvid_monitor_cli)
endif()

# ---- Unit & Integration Tests ----
if(LVM_BUILD_TESTS)
  enable_testing()

  function(lvm_add_test_target name src_file)
    add_executable(${name} ${src_file})
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(${name} PRIVATE lanvid_monitor_core_static)
    lvm_configure_target(${name})
    lvm_apply_runtime_rpath(${name})
    lvm_copy_windows_runtime_dlls(${name})
    add_test(NAME ${name} COMMAND ${name} WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
  endfunction()

  lvm_add_test_target(test_frame_mailbox    tests/test_frame_mailbox.cpp)
  lvm_add_test_target(test_source_registry  tests/test_source_registry.cpp)
  lvm_add_test_target(test_watchdog_fsm     tests/test_watchdog_fsm.cpp)
  lvm_add_test_target(test_config_store     tests/test_config_store.cpp)
  lvm_add_test_target(test_lanvid_loopback  tests/test_lanvid_loopback.cpp)
  lvm_add_test_target(test_vcam_and_9streams tests/test_vcam_and_9streams.cpp)
  lvm_add_test_target(test_universal_tally_all_transports_and_vcam tests/test_universal_tally_all_transports_and_vcam.cpp)
  lvm_add_test_target(test_monitor_cyrillic_paths_and_zero_cwd_writes tests/test_monitor_cyrillic_paths_and_zero_cwd_writes.cpp)
  if(EXISTS "${ULLC_CODEC_DIR}/libullc/include/ullc/d3d11_receiver.hpp")
    target_include_directories(test_universal_tally_all_transports_and_vcam PRIVATE "${ULLC_CODEC_DIR}/libullc/include")
    target_compile_definitions(test_universal_tally_all_transports_and_vcam PRIVATE LVM_HAS_ULLC_HEADERS=1)
  endif()
  find_program(LVM_LVDIAG_INSPECT_EXE
    NAMES lvdiag_inspect lvdiag_inspect.exe
    HINTS "${LANVID_SDK_DIR}/bin" "${CMAKE_CURRENT_SOURCE_DIR}/../sdk-win64/bin"
  )
  if(LVM_LVDIAG_INSPECT_EXE)
    target_compile_definitions(test_universal_tally_all_transports_and_vcam PRIVATE
      LVDIAG_INSPECT_EXE="${LVM_LVDIAG_INSPECT_EXE}"
    )
  endif()
  if(WIN32 AND TARGET lanvid_virtual_cam)
    add_dependencies(test_vcam_and_9streams lanvid_virtual_cam)
    target_link_libraries(test_vcam_and_9streams PRIVATE ole32 oleaut32 strmiids uuid advapi32)
    add_custom_command(TARGET test_vcam_and_9streams POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:lanvid_virtual_cam>
        $<TARGET_FILE_DIR:test_vcam_and_9streams>/LanVidVirtualCam.dll
      COMMENT "Copying LanVidVirtualCam.dll next to test_vcam_and_9streams"
    )
  endif()
endif()

# ---- Native Cross-Platform Desktop UI (macOS Metal / Windows D3D11 / Linux Vulkan-OpenGL) ----
if(LVM_BUILD_UI)
  add_subdirectory(apps/monitor_ui)
endif()
