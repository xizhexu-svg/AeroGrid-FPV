# SPDX-License-Identifier: GPL-2.0-only
cmake_minimum_required(VERSION 3.22)
project(fpv_quadrx C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(FPV_BUILD_CLI_TOOLS "Also build kepyur desktop CLI tools (kp_live, kp_replay)" OFF)
option(FPV_BUILD_LEGACY_DISPLAY "Also build single-channel fpv-display viewer" OFF)
option(FPV_FETCH_SDL3 "Fetch SDL3 via FetchContent if not installed on the system" OFF)

if(WIN32)
  list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
  set(_LIBUSB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/deps/libusb")
  set(_LIBUSB_DLL "${_LIBUSB_ROOT}/VS2022/MS64/dll/libusb-1.0.dll")
  set(_SDL3_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/deps/sdl3/SDL3-3.2.10")
  set(_SDL3_DLL "${_SDL3_ROOT}/lib/x64/SDL3.dll")
  set(_ZLIB_SRC "${CMAKE_CURRENT_SOURCE_DIR}/deps/zlib/zlib-1.3.1")
  if(EXISTS "${_LIBUSB_ROOT}/include")
    include_directories("${_LIBUSB_ROOT}/include")
  endif()
  if(EXISTS "${_SDL3_ROOT}/cmake" AND NOT DEFINED SDL3_DIR)
    set(SDL3_DIR "${_SDL3_ROOT}/cmake" CACHE PATH "Prebuilt SDL3 cmake dir")
  endif()
endif()

set(KEPYUR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/kepyur")
set(WSDR_DIR "${KEPYUR_DIR}/third_party/wifi-sdr")
set(DEVOURER_DIR "${WSDR_DIR}/external/devourer")

if(NOT EXISTS "${DEVOURER_DIR}/CMakeLists.txt")
  message(FATAL_ERROR
    "Submodules not initialized. Run:\n"
    "  git submodule update --init third_party/kepyur\n"
    "  git -C third_party/kepyur submodule update --init third_party/wifi-sdr\n"
    "  git -C third_party/kepyur/third_party/wifi-sdr submodule update --init external/devourer")
endif()

find_package(Threads REQUIRED)

# zlib: compile static library from deps/zlib on Windows so no zlib1.dll is needed.
if(WIN32 AND EXISTS "${_ZLIB_SRC}/CMakeLists.txt")
  set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
  add_subdirectory("${_ZLIB_SRC}" zlib EXCLUDE_FROM_ALL)
  if(NOT TARGET ZLIB::ZLIB)
    add_library(ZLIB::ZLIB ALIAS zlibstatic)
  endif()
  set(FPV_ZLIB_INCLUDE "${_ZLIB_SRC}" "${CMAKE_CURRENT_BINARY_DIR}/zlib")
  include_directories(${FPV_ZLIB_INCLUDE})
else()
  find_package(ZLIB REQUIRED)
endif()

find_package(PkgConfig QUIET)

# Locate SDL3: prefer CMake config (prebuilt deps/sdl3 or vcpkg), then pkg-config, then optional FetchContent.
find_package(SDL3 CONFIG QUIET)
if(TARGET SDL3::SDL3)
  set(FPV_SDL3_TARGET SDL3::SDL3)
else()
  if(PkgConfig_FOUND)
    pkg_check_modules(SDL3 QUIET IMPORTED_TARGET sdl3)
  endif()
  if(TARGET PkgConfig::SDL3)
    set(FPV_SDL3_TARGET PkgConfig::SDL3)
  elseif(FPV_FETCH_SDL3)
    include(FetchContent)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
      SDL3
      GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
      GIT_TAG release-3.2.10
      GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(SDL3)
    set(FPV_SDL3_TARGET SDL3::SDL3)
  else()
    message(FATAL_ERROR
      "SDL3 not found. Expected at ${_SDL3_ROOT}/cmake or via system install.")
  endif()
endif()

# ---- 1. devourer (RTL8822B / 8822C / 8822E only) ----
foreach(opt JAGUAR1 8814 JAGUAR2_8821C 8733B KESTREL_8852B KESTREL_8852C)
  set(DEVOURER_${opt} OFF CACHE BOOL "" FORCE)
endforeach()
foreach(opt JAGUAR2_8822B JAGUAR3_8822C JAGUAR3_8822E)
  set(DEVOURER_${opt} ON CACHE BOOL "" FORCE)
endforeach()
add_subdirectory("${DEVOURER_DIR}" devourer EXCLUDE_FROM_ALL)

# ---- 2. On-chip MIPS16e2 RX streamer headers (stream8822b.h, stream8822c.h) ----
find_program(MIPS_AS mipsel-linux-gnu-as)
find_program(MIPS_LD mipsel-linux-gnu-ld)
find_program(MIPS_OBJCOPY mipsel-linux-gnu-objcopy)
find_program(XXD xxd)

set(PREBUILT_FW_DIR "${CMAKE_CURRENT_SOURCE_DIR}/generated/wsdr_fw" CACHE PATH "Pre-generated MIPS16e2 firmware header directory")
if(MIPS_AS AND MIPS_LD AND MIPS_OBJCOPY AND XXD)
  set(WSDR_FW_INCLUDE "${CMAKE_CURRENT_BINARY_DIR}/wsdr_fw")
  file(MAKE_DIRECTORY "${WSDR_FW_INCLUDE}")
  set(WSDR_FW_HEADERS)
  function(fpv_add_fw name text_addr src_dir)
    set(src "${src_dir}/${name}.S")
    add_custom_command(
      OUTPUT "${WSDR_FW_INCLUDE}/${name}.h"
      COMMAND ${MIPS_AS} -EL -march=mips32r2 -mips16 -mmips16e2 "${src}" -o "${WSDR_FW_INCLUDE}/${name}.o"
      COMMAND ${MIPS_LD} -EL -Ttext=${text_addr} -e _start -o "${WSDR_FW_INCLUDE}/${name}.elf" "${WSDR_FW_INCLUDE}/${name}.o"
      COMMAND ${MIPS_OBJCOPY} -O binary -j .text "${WSDR_FW_INCLUDE}/${name}.elf" "${WSDR_FW_INCLUDE}/${name}.bin"
      COMMAND ${CMAKE_COMMAND} -E chdir "${WSDR_FW_INCLUDE}" ${XXD} -i "${name}.bin" "${name}.h"
      DEPENDS "${src}"
      COMMENT "Assembling MIPS16e2 ${name} @ ${text_addr}")
    list(APPEND WSDR_FW_HEADERS "${WSDR_FW_INCLUDE}/${name}.h")
    set(WSDR_FW_HEADERS "${WSDR_FW_HEADERS}" PARENT_SCOPE)
  endfunction()
  fpv_add_fw(stream8822b 0x80000230 "${CMAKE_CURRENT_SOURCE_DIR}/src/fw")
  fpv_add_fw(stream8822c 0x8003003c "${WSDR_DIR}/src/fw")
  add_custom_target(wsdr_fw DEPENDS ${WSDR_FW_HEADERS})
  message(STATUS "fpv-quadrx: assembling MIPS16e2 firmware locally with ${MIPS_AS}")
elseif(EXISTS "${PREBUILT_FW_DIR}/stream8822b.h" AND EXISTS "${PREBUILT_FW_DIR}/stream8822c.h")
  set(WSDR_FW_INCLUDE "${PREBUILT_FW_DIR}")
  add_custom_target(wsdr_fw)
  message(STATUS "fpv-quadrx: using pre-generated MIPS16e2 firmware headers from ${WSDR_FW_INCLUDE}")
else()
  message(FATAL_ERROR
    "MIPS16e2 firmware headers (stream8822b.h, stream8822c.h) not found and mipsel-linux-gnu-as is not installed.")
endif()

# ---- 3. Runtime hooks + shared third-party patcher + wsdrcore (RX subset of wifi-sdr) ----
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(PATCHED_DIR "${CMAKE_CURRENT_BINARY_DIR}/patched")
set(_PATCH_ARGS --root "${CMAKE_CURRENT_SOURCE_DIR}" --out "${PATCHED_DIR}")
if(WIN32)
  list(APPEND _PATCH_ARGS --win32)
endif()
execute_process(
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/apply_patches.py" ${_PATCH_ARGS}
  RESULT_VARIABLE _PATCH_RC
)
if(NOT _PATCH_RC EQUAL 0)
  message(FATAL_ERROR "scripts/apply_patches.py failed with exit code ${_PATCH_RC}")
endif()

add_library(fpv_hooks STATIC "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/picture_hooks.cpp")
target_include_directories(fpv_hooks PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/platform")
target_compile_options(fpv_hooks PRIVATE -O2 -Wall -Wextra)

set(PATCHED_RECEIVER "${PATCHED_DIR}/receiver.cpp")
set(WSDR_SESSION_SRC "${PATCHED_DIR}/session.cpp")

add_library(wsdrcore STATIC
  "${WSDR_DIR}/src/rtlreg.cpp"
  "${WSDR_SESSION_SRC}"
  "${WSDR_DIR}/src/la88xx.cpp"
  "${WSDR_DIR}/src/cpu88xx.cpp"
  "${WSDR_DIR}/src/c2h88xx.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/wsdr_unwedge/bank_assembler.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/wsdr_unwedge/stream88xx.cpp"
  "${WSDR_DIR}/src/cpu8822c.cpp"
  "${WSDR_DIR}/src/stream_cu.cpp"
  "${PATCHED_RECEIVER}"
  "${WSDR_DIR}/src/usbmode.cpp"
)
target_include_directories(wsdrcore PUBLIC
  "${PATCHED_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/wsdr_unwedge"
  "${WSDR_DIR}/src"
  "${DEVOURER_DIR}/examples/common"
  "${WSDR_FW_INCLUDE}"
)
target_link_libraries(wsdrcore PUBLIC devourer fpv_hooks)
add_dependencies(wsdrcore wsdr_fw)
target_compile_options(wsdrcore PRIVATE -O2 -Wall -Wextra)
set_source_files_properties("${PATCHED_RECEIVER}" PROPERTIES
  COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/src/platform/picture_hooks.h")

# ---- 4. kepyur DSP (analog NTSC/PAL + HDZero) ----
include("${KEPYUR_DIR}/native/dsp/sources.cmake")
add_library(kepyur_dsp STATIC ${KEPYUR_DSP_SOURCES})
target_include_directories(kepyur_dsp PUBLIC "${KEPYUR_DIR}/native/dsp")
target_compile_options(kepyur_dsp PRIVATE -O3 -ffast-math -Wall -Wextra)

set(HDZ_DSP_DIR "${KEPYUR_DIR}/native/dsp/hdz")
set(HDZ_DSP_SOURCES
  "${HDZ_DSP_DIR}/tables.cpp"
  "${PATCHED_DIR}/blocks.cpp"
  "${PATCHED_DIR}/resample.cpp"
  "${HDZ_DSP_DIR}/fft.cpp"
  "${PATCHED_DIR}/frontend.cpp"
  "${PATCHED_DIR}/datalink.cpp"
  "${PATCHED_DIR}/hdz.cpp"
  "${HDZ_DSP_DIR}/select.cpp"
)
add_library(hdz_dsp STATIC ${HDZ_DSP_SOURCES})
target_include_directories(hdz_dsp BEFORE PUBLIC "${PATCHED_DIR}")
target_include_directories(hdz_dsp PUBLIC "${HDZ_DSP_DIR}")
target_compile_options(hdz_dsp PRIVATE -O3 -ffast-math -Wall -Wextra)
set_source_files_properties("${PATCHED_DIR}/frontend.cpp" PROPERTIES
  COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/src/platform/picture_hooks.h")

# ---- 5. kepyur Radio (with Windows/macOS multi-core affinity + race-free per-instance USB targeting) ----
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(CORES_SRC "${KEPYUR_DIR}/native/radio/cores.cpp")
else()
  set(CORES_SRC "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/cores_platform.cpp")
endif()

set(PATCHED_WATCH_ANALOG "${PATCHED_DIR}/watch_analog.cpp")
set(PATCHED_RADIO "${PATCHED_DIR}/radio.cpp")

add_library(kepyur_radio STATIC
  "${PATCHED_RADIO}"
  "${PATCHED_WATCH_ANALOG}"
  "${PATCHED_DIR}/watch_hdz.cpp"
  "${PATCHED_DIR}/rules.cpp"
  "${KEPYUR_DIR}/native/radio/blind_spot_repair.cpp"
  "${CORES_SRC}"
)
target_include_directories(kepyur_radio BEFORE PUBLIC "${PATCHED_DIR}")
target_include_directories(kepyur_radio PUBLIC "${KEPYUR_DIR}/native/radio")
target_link_libraries(kepyur_radio PUBLIC kepyur_dsp hdz_dsp wsdrcore fpv_hooks Threads::Threads)
if(APPLE)
  target_link_libraries(kepyur_radio PUBLIC "-framework CoreFoundation" "-framework IOKit")
endif()
target_compile_options(kepyur_radio PRIVATE -O2 -Wall -Wextra)
set_source_files_properties("${PATCHED_WATCH_ANALOG}" PROPERTIES
  COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/src/platform/picture_hooks.h")
if(APPLE)
  set_source_files_properties("${PATCHED_RADIO}" PROPERTIES
    COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/src/platform/macos_compat.h;-include;${CMAKE_CURRENT_SOURCE_DIR}/src/platform/picture_hooks.h;-include;${CMAKE_CURRENT_SOURCE_DIR}/src/status_parse.h")
elseif(WIN32)
  set_source_files_properties("${PATCHED_RADIO}" PROPERTIES
    COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/src/platform/win32_compat.h;-include;${CMAKE_CURRENT_SOURCE_DIR}/src/platform/picture_hooks.h;-include;${CMAKE_CURRENT_SOURCE_DIR}/src/status_parse.h")
else()
  set_source_files_properties("${PATCHED_RADIO}" PROPERTIES
    COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/src/platform/picture_hooks.h;-include;${CMAKE_CURRENT_SOURCE_DIR}/src/status_parse.h")
endif()

function(fpv_copy_win_dlls _tgt)
  if(WIN32)
    if(EXISTS "${_SDL3_DLL}")
      add_custom_command(TARGET ${_tgt} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_SDL3_DLL}" "$<TARGET_FILE_DIR:${_tgt}>")
    endif()
    if(EXISTS "${_LIBUSB_DLL}")
      add_custom_command(TARGET ${_tgt} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_LIBUSB_DLL}" "$<TARGET_FILE_DIR:${_tgt}>")
    endif()
  endif()
endfunction()

# ---- 6. fpv-quadrx (Multi-Channel 4+ Receiver HDZero & Analog Ground Station) ----
set(FPV_QUAD_SOURCES
  src/main_quad.cpp
  src/quad_layout.cpp
  src/quad_config.cpp
  src/quad_hud.cpp
  src/receiver_slot.cpp
  src/status_parse.cpp
  src/recorder.cpp
  src/diag_capture.cpp
  src/usb_devices.cpp
  src/auto_record_controller.cpp
  src/auto_card_manager.cpp
  src/ui_font.cpp
  src/ui_draw.cpp
  src/quad_settings_ui.cpp
  src/hdz_osd.cpp
  src/hdz_osd_draw.cpp
)
if(WIN32)
  list(APPEND FPV_QUAD_SOURCES src/platform/win_libusb_env.cpp)
endif()

add_executable(fpv-quadrx ${FPV_QUAD_SOURCES})
target_include_directories(fpv-quadrx PRIVATE src deps/stb)
target_link_libraries(fpv-quadrx PRIVATE kepyur_radio ${FPV_SDL3_TARGET} ZLIB::ZLIB Threads::Threads)
if(WIN32)
  target_link_libraries(fpv-quadrx PRIVATE winmm)
elseif(APPLE)
  target_link_libraries(fpv-quadrx PRIVATE "-framework CoreFoundation" "-framework IOKit")
endif()
target_compile_options(fpv-quadrx PRIVATE -O2 -Wall -Wextra)
fpv_copy_win_dlls(fpv-quadrx)
add_custom_command(TARGET fpv-quadrx POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:fpv-quadrx>/osd"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/assets/osd/BTFL_000.bmp"
          "$<TARGET_FILE_DIR:fpv-quadrx>/osd/BTFL_000.bmp")

# ---- 7. Optional legacy single-channel fpv-display viewer ----
if(FPV_BUILD_LEGACY_DISPLAY)
  add_executable(fpv-display
    src/main.cpp
    src/hud.cpp
    src/status_parse.cpp
    src/recorder.cpp
    src/config.cpp
    src/usb_devices.cpp
  )
  target_include_directories(fpv-display PRIVATE src)
  target_link_libraries(fpv-display PRIVATE kepyur_radio ${FPV_SDL3_TARGET} ZLIB::ZLIB Threads::Threads)
  target_compile_options(fpv-display PRIVATE -O2 -Wall -Wextra)
  fpv_copy_win_dlls(fpv-display)
endif()

# ---- 8. Optional CLI diagnostic tools ----
if(FPV_BUILD_CLI_TOOLS)
  add_executable(kp_live "${KEPYUR_DIR}/native/tools/kp_live.cpp")
  target_link_libraries(kp_live PRIVATE kepyur_radio Threads::Threads)
  target_compile_options(kp_live PRIVATE -O2 -Wall)

  add_executable(kp_replay "${KEPYUR_DIR}/native/tools/kp_replay.cpp")
  target_link_libraries(kp_replay PRIVATE kepyur_dsp)
  target_compile_options(kp_replay PRIVATE -O2 -Wall)

  add_executable(wsdr_usbmode "${WSDR_DIR}/src/wsdr_usbmode.cpp")
  target_link_libraries(wsdr_usbmode PRIVATE wsdrcore)
  target_compile_options(wsdr_usbmode PRIVATE -O2 -Wall)
endif()

# ---- 9. Unit tests (no hardware required) ----
enable_testing()
set(FPV_UNIT_TEST_SOURCES
  tests/unit_tests.cpp
  src/status_parse.cpp
  src/recorder.cpp
  src/config.cpp
  src/usb_devices.cpp
)
if(WIN32)
  list(APPEND FPV_UNIT_TEST_SOURCES src/platform/win_libusb_env.cpp)
endif()
add_executable(fpv_unit_tests ${FPV_UNIT_TEST_SOURCES})
target_include_directories(fpv_unit_tests PRIVATE src)
target_link_libraries(fpv_unit_tests PRIVATE kepyur_radio ZLIB::ZLIB Threads::Threads)
if(APPLE)
  target_link_libraries(fpv_unit_tests PRIVATE "-framework CoreFoundation" "-framework IOKit")
endif()
target_compile_options(fpv_unit_tests PRIVATE -O2 -Wall -Wextra -UNDEBUG)
fpv_copy_win_dlls(fpv_unit_tests)
add_test(NAME fpv_unit_tests COMMAND fpv_unit_tests)

set(FPV_QUAD_TEST_SOURCES
  tests/quad_tests.cpp
  src/quad_layout.cpp
  src/quad_config.cpp
  src/usb_devices.cpp
  src/auto_record_controller.cpp
  src/auto_card_manager.cpp
  src/recorder.cpp
  src/diag_capture.cpp
  src/status_parse.cpp
  src/hdz_osd.cpp
)
if(WIN32)
  list(APPEND FPV_QUAD_TEST_SOURCES src/platform/win_libusb_env.cpp)
endif()
add_executable(fpv_quad_tests ${FPV_QUAD_TEST_SOURCES})
target_include_directories(fpv_quad_tests PRIVATE src)
target_link_libraries(fpv_quad_tests PRIVATE kepyur_radio ${FPV_SDL3_TARGET} ZLIB::ZLIB Threads::Threads)
if(APPLE)
  target_link_libraries(fpv_quad_tests PRIVATE "-framework CoreFoundation" "-framework IOKit")
endif()
target_compile_options(fpv_quad_tests PRIVATE -O2 -Wall -Wextra -UNDEBUG)
fpv_copy_win_dlls(fpv_quad_tests)
add_test(NAME fpv_quad_tests COMMAND fpv_quad_tests)
