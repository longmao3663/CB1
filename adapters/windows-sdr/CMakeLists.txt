# SPDX-License-Identifier: GPL-2.0-or-later
# Separate default-off native D3D11 candidate. No dependency on GLES/VA/DRM.
cmake_minimum_required(VERSION 3.22)
project(CB1_Windows_SDR LANGUAGES C)
if(NOT WIN32 OR NOT MINGW)
  message(FATAL_ERROR "Native D3D11 candidate currently requires the MinGW UCRT toolchain")
endif()
find_package(PkgConfig REQUIRED)
pkg_check_modules(LP REQUIRED IMPORTED_TARGET libplacebo>=7.420.0)
pkg_check_modules(AV REQUIRED IMPORTED_TARGET libavutil libavcodec libavformat)
set(CB1 "${CMAKE_CURRENT_SOURCE_DIR}/../..")
add_library(dvbridge_sdr_d3d11 STATIC
  "${CB1}/src/dvbridge_sdr_d3d11.c"
  "${CB1}/src/dvbridge_core.c" "${CB1}/src/dvbridge_placebo.c"
  "${CB1}/src/dvbridge_policy.c" "${CB1}/src/cb1_hdr10_expert.c"
  "${CB1}/src/dvbridge_creative.c" "${CB1}/src/cb1_master_ipt.c"
  "${CB1}/src/cb1_master_reference.c" "${CB1}/adapters/mpv/dv_host.c")
target_compile_features(dvbridge_sdr_d3d11 PUBLIC c_std_11)
target_compile_options(dvbridge_sdr_d3d11 PRIVATE -ffunction-sections -fdata-sections)
target_include_directories(dvbridge_sdr_d3d11 PUBLIC "${CB1}/src" "${CB1}/adapters/mpv")
target_link_libraries(dvbridge_sdr_d3d11 PUBLIC PkgConfig::LP PkgConfig::AV)
target_link_options(dvbridge_sdr_d3d11 INTERFACE -Wl,--gc-sections)
option(CB1_D3D11_TESTS "Build offscreen hardware tests" ON)
if(CB1_D3D11_TESTS)
  add_executable(cb1-d3d11-reshape "${CB1}/tests/d3d11_reshape.c")
  target_link_libraries(cb1-d3d11-reshape PRIVATE PkgConfig::LP)
  target_compile_options(cb1-d3d11-reshape PRIVATE -UNDEBUG)
  enable_testing()
  add_test(NAME cb1-d3d11-reshape COMMAND cb1-d3d11-reshape)
  add_executable(cb1-d3d11-sdr-decode "${CB1}/tests/d3d11_sdr_decode.c")
  target_link_libraries(cb1-d3d11-sdr-decode PRIVATE dvbridge_sdr_d3d11)
endif()
include(GNUInstallDirs)
configure_file(dvbridge-sdr-d3d11.pc.in dvbridge-sdr-d3d11.pc @ONLY)
install(TARGETS dvbridge_sdr_d3d11 ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES "${CB1}/src/dvbridge_sdr_d3d11.h"
  "${CB1}/src/dvbridge_core.h" "${CB1}/src/dvbridge_placebo.h"
  "${CB1}/src/dvbridge_policy.h" "${CB1}/src/dvbridge_metadata_bounds.h"
  "${CB1}/adapters/mpv/dv_host.h" DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/cb1)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/dvbridge-sdr-d3d11.pc" DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
