include(FetchContent)

# ---- 1. Find SDL3 (system/Homebrew first, FetchContent fallback for Windows/Linux CI) ----
find_package(SDL3 QUIET CONFIG)
if(NOT SDL3_FOUND AND NOT WIN32)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(SDL3_PC QUIET IMPORTED_TARGET sdl3)
    if(SDL3_PC_FOUND)
      add_library(SDL3::SDL3 ALIAS PkgConfig::SDL3_PC)
      set(SDL3_FOUND TRUE)
    endif()
  endif()
endif()

if(NOT SDL3_FOUND)
  message(STATUS "LanVidMonitor UI: SDL3 not found locally -> fetching SDL3 release-3.2.8 via FetchContent")
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TESTS OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    sdl3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-3.2.8
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(sdl3)
endif()

# ---- 2. Fetch Dear ImGui v1.91.8 (official SDL3 + SDL_Renderer3 backends) ----
FetchContent_Declare(
  imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.91.8
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)

set(LVM_IMGUI_SOURCES
  "${imgui_SOURCE_DIR}/imgui.cpp"
  "${imgui_SOURCE_DIR}/imgui_draw.cpp"
  "${imgui_SOURCE_DIR}/imgui_tables.cpp"
  "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
  "${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp"
  "${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp"
)
if(WIN32)
  list(APPEND LVM_IMGUI_SOURCES "${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp")
endif()

add_library(lvm_imgui STATIC ${LVM_IMGUI_SOURCES})
target_include_directories(lvm_imgui PUBLIC
  "${imgui_SOURCE_DIR}"
  "${imgui_SOURCE_DIR}/backends"
)
target_link_libraries(lvm_imgui PUBLIC SDL3::SDL3)
if(WIN32)
  target_link_libraries(lvm_imgui PUBLIC d3d11 dxgi d3dcompiler)
endif()
if(MSVC)
  target_compile_options(lvm_imgui PRIVATE /W0)
else()
  target_compile_options(lvm_imgui PRIVATE -w)
endif()

# ---- 3. Native LanVid Monitor Desktop Application ----
set(LVM_UI_SOURCES
  main.cpp
  app/monitor_app.cpp
  app/vcam_exporter.cpp
  app/video_texture.cpp
  theme/i18n.cpp
  theme/qr_code.cpp
  theme/studio_theme.cpp
  theme/studio_icons.cpp
  theme/studio_widgets.cpp
  views/top_bar_view.cpp
  views/monitor_view.cpp
  views/sources_view.cpp
  views/telemetry_view.cpp
)
if(LVM_BUILD_SHARED)
  list(APPEND LVM_UI_SOURCES
    "${CMAKE_SOURCE_DIR}/src/vcam/vcam_registry.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/config_store.cpp"
  )
endif()

add_executable(lanvid_monitor_app ${LVM_UI_SOURCES})
if(WIN32)
  target_sources(lanvid_monitor_app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/resources/lanvid_monitor.rc)
endif()
set_target_properties(lanvid_monitor_app PROPERTIES
  OUTPUT_NAME "LanVidMonitor"
)
if(WIN32)
  # True Windows GUI subsystem (zero black console window) while keeping standard main() entry point
  set_target_properties(lanvid_monitor_app PROPERTIES WIN32_EXECUTABLE ON)
  if(MSVC)
    target_link_options(lanvid_monitor_app PRIVATE /ENTRY:mainCRTStartup)
  elseif(MINGW)
    target_link_options(lanvid_monitor_app PRIVATE -mwindows)
  endif()
endif()

target_include_directories(lanvid_monitor_app PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_SOURCE_DIR}/src"
)

if(LVM_BUILD_SHARED)
  target_link_libraries(lanvid_monitor_app PRIVATE lanvid_monitor_core lvm_imgui SDL3::SDL3)
  target_compile_definitions(lanvid_monitor_app PRIVATE LVM_USE_SHARED=1)
  if(WIN32)
    add_custom_command(TARGET lanvid_monitor_app POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:lanvid_monitor_core>
        $<TARGET_FILE_DIR:lanvid_monitor_app>
    )
  endif()
else()
  target_link_libraries(lanvid_monitor_app PRIVATE lanvid_monitor_core_static lvm_imgui SDL3::SDL3)
endif()

if(EXISTS "${ULLC_CODEC_DIR}/libullc/include/ullc/color_match_solver.hpp")
  target_include_directories(lanvid_monitor_app PRIVATE "${ULLC_CODEC_DIR}/libullc/include")
  target_compile_definitions(lanvid_monitor_app PRIVATE LVM_HAS_COLOR_MATCH=1)
  message(STATUS "LanVidMonitor: enabled Studio Auto Camera Match coordinator & perceptual Oklab grader")
endif()

if(WIN32 AND LVM_ENABLE_ULLC)
  if(NOT TARGET ullc_d3d11_receiver AND EXISTS "${ULLC_CODEC_DIR}/CMakeLists.txt")
    set(ULLC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(ULLC_BUILD_BENCH OFF CACHE BOOL "" FORCE)
    set(ULLC_BUILD_GPU_BENCH OFF CACHE BOOL "" FORCE)
    add_subdirectory("${ULLC_CODEC_DIR}" "${CMAKE_BINARY_DIR}/_ullc_codec" EXCLUDE_FROM_ALL)
  endif()
  if(TARGET ullc_d3d11_receiver)
    target_link_libraries(lanvid_monitor_app PRIVATE ullc_d3d11_receiver)
    target_compile_definitions(lanvid_monitor_app PRIVATE LVM_HAS_ULLC_D3D11=1)
    message(STATUS "LanVidMonitor: enabled ULLC v12.2 D3D11 Zero-Copy + ALLOW_TEARING backend")
  endif()
endif()

lvm_configure_target(lanvid_monitor_app)
lvm_apply_runtime_rpath(lanvid_monitor_app)
lvm_copy_windows_runtime_dlls(lanvid_monitor_app)

if(WIN32 AND TARGET lanvid_virtual_cam)
  add_dependencies(lanvid_monitor_app lanvid_virtual_cam)
  add_custom_command(TARGET lanvid_monitor_app POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:lanvid_virtual_cam>
      $<TARGET_FILE_DIR:lanvid_monitor_app>
  )
endif()

# Also copy SDL3.dll on Windows if SDL3 is shared
if(WIN32 AND TARGET SDL3::SDL3)
  add_custom_command(TARGET lanvid_monitor_app POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:SDL3::SDL3>
      $<TARGET_FILE_DIR:lanvid_monitor_app>
    COMMAND_EXPAND_LISTS
  )
endif()

if(LVM_BUILD_TESTS)
  add_executable(test_monitor_ui_glyph_coverage
    ${CMAKE_SOURCE_DIR}/tests/test_monitor_ui_glyph_coverage.cpp
    theme/studio_theme.cpp
  )
  target_include_directories(test_monitor_ui_glyph_coverage PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(test_monitor_ui_glyph_coverage PRIVATE lvm_imgui)
  target_compile_definitions(test_monitor_ui_glyph_coverage PRIVATE
    LVM_MONITOR_UI_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
  )
  lvm_configure_target(test_monitor_ui_glyph_coverage)
  add_test(NAME test_monitor_ui_glyph_coverage COMMAND test_monitor_ui_glyph_coverage)
endif()
