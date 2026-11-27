find_package(Threads REQUIRED)

set(LVM_PLATFORM_LIBS "")

if(APPLE)
  find_library(LVM_COREAUDIO_FRAMEWORK CoreAudio REQUIRED)
  find_library(LVM_AUDIOTOOLBOX_FRAMEWORK AudioToolbox REQUIRED)
  find_library(LVM_COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
  list(APPEND LVM_PLATFORM_LIBS
    ${LVM_COREAUDIO_FRAMEWORK}
    ${LVM_AUDIOTOOLBOX_FRAMEWORK}
    ${LVM_COREFOUNDATION_FRAMEWORK}
  )
elseif(WIN32)
  list(APPEND LVM_PLATFORM_LIBS
    ws2_32
    iphlpapi
    ole32
    avrt
    winmm
    dnsapi
    shell32
  )
else()
  # Linux: dlopen for PulseAudio/PipeWire/ALSA and Avahi + POSIX sockets + rt
  list(APPEND LVM_PLATFORM_LIBS ${CMAKE_DL_LIBS})
  find_library(LVM_RT_LIB rt)
  if(LVM_RT_LIB)
    list(APPEND LVM_PLATFORM_LIBS ${LVM_RT_LIB})
  endif()
endif()

function(lvm_configure_target tgt)
  if(MSVC)
    target_compile_options(${tgt} PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
    target_compile_definitions(${tgt} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wpedantic -Wno-unused-parameter)
    if(LVM_ENABLE_ASAN AND LVM_ENABLE_TSAN)
      message(FATAL_ERROR "Cannot enable both LVM_ENABLE_ASAN and LVM_ENABLE_TSAN simultaneously")
    endif()
    if(LVM_ENABLE_ASAN)
      target_compile_options(${tgt} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -g)
      target_link_options(${tgt} PRIVATE -fsanitize=address,undefined)
    elseif(LVM_ENABLE_TSAN)
      target_compile_options(${tgt} PRIVATE -fsanitize=thread -fno-omit-frame-pointer -g)
      target_link_options(${tgt} PRIVATE -fsanitize=thread)
    endif()
  endif()
endfunction()

function(lvm_apply_runtime_rpath tgt)
  set(_rpaths)
  if(APPLE)
    list(APPEND _rpaths "@loader_path" "@loader_path/../lib")
  elseif(UNIX)
    list(APPEND _rpaths "$ORIGIN" "$ORIGIN/../lib")
  endif()
  if(LVM_LANVID_RUNTIME_DIR)
    list(APPEND _rpaths "${LVM_LANVID_RUNTIME_DIR}")
  endif()
  if(_rpaths)
    set_target_properties(${tgt} PROPERTIES
      BUILD_RPATH "${_rpaths}"
      INSTALL_RPATH "${_rpaths}"
    )
  endif()
endfunction()

function(lvm_copy_windows_runtime_dlls tgt)
  if(WIN32 AND LVM_LANVID_RUNTIME_DIR)
    set(_lv_dll "${LVM_LANVID_RUNTIME_DIR}/lanvid_core.dll")
    if(NOT EXISTS "${_lv_dll}")
      set(_lv_dll "${LVM_LANVID_RUNTIME_DIR}/../bin/lanvid_core.dll")
    endif()
    if(EXISTS "${_lv_dll}")
      add_custom_command(TARGET ${tgt} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_lv_dll}" "$<TARGET_FILE_DIR:${tgt}>"
      )
    endif()
  endif()
endfunction()
