# SPDX-License-Identifier: GPL-2.0-only
# Lightweight FindPkgConfig shim for Windows builds without pkg-config installed.
# Provides PkgConfig::libusb backed by prebuilt libusb 1.0.29 in deps/libusb.

set(PkgConfig_FOUND TRUE)
set(PKG_CONFIG_FOUND TRUE)

function(pkg_check_modules _prefix)
  set(_options REQUIRED QUIET IMPORTED_TARGET)
  cmake_parse_arguments(_PCM "${_options}" "" "" ${ARGN})
  set(_mod "${_PCM_UNPARSED_ARGUMENTS}")

  if("${_mod}" STREQUAL "libusb-1.0")
    set(_libusb_root "${CMAKE_SOURCE_DIR}/deps/libusb")
    find_path(_libusb_inc NAMES libusb.h PATHS "${_libusb_root}/include" NO_DEFAULT_PATH)
    find_library(_libusb_lib NAMES libusb-1.0 PATHS "${_libusb_root}/VS2022/MS64/dll" NO_DEFAULT_PATH)
    if(_libusb_inc AND _libusb_lib)
      if(_PCM_IMPORTED_TARGET AND NOT TARGET "PkgConfig::${_prefix}")
        add_library("PkgConfig::${_prefix}" SHARED IMPORTED)
        set_target_properties("PkgConfig::${_prefix}" PROPERTIES
          IMPORTED_IMPLIB "${_libusb_lib}"
          IMPORTED_LOCATION "${_libusb_root}/VS2022/MS64/dll/libusb-1.0.dll"
          INTERFACE_INCLUDE_DIRECTORIES "${_libusb_inc}"
        )
      endif()
      set("${_prefix}_FOUND" TRUE PARENT_SCOPE)
      set("${_prefix}_INCLUDE_DIRS" "${_libusb_inc}" PARENT_SCOPE)
      set("${_prefix}_LIBRARIES" "${_libusb_lib}" PARENT_SCOPE)
    else()
      if(_PCM_REQUIRED)
        message(FATAL_ERROR "FindPkgConfig shim: libusb-1.0 not found under ${_libusb_root}")
      endif()
      set("${_prefix}_FOUND" FALSE PARENT_SCOPE)
    endif()
  else()
    set("${_prefix}_FOUND" FALSE PARENT_SCOPE)
  endif()
endfunction()
