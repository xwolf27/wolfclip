cmake_minimum_required(VERSION 3.24)
project(wolfclip VERSION 0.3.3 LANGUAGES C CXX RC)
configure_file(res/version.h.in ${CMAKE_BINARY_DIR}/generated/version.h @ONLY)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Filled in by scripts/fetch-obs.ps1:
#   third_party/obs/src      OBS source at the release tag (headers only)
#   third_party/obs/lib      obs.lib import library generated from obs.dll
#   third_party/obs/runtime  the release's runtime (bin/64bit, core/, data/)
#   third_party/httplib.h    cpp-httplib single header
set(OBS_SRC     ${CMAKE_SOURCE_DIR}/third_party/obs/src CACHE PATH "OBS source tree")
set(OBS_LIB_DIR ${CMAKE_SOURCE_DIR}/third_party/obs/lib CACHE PATH "Dir with obs.lib")
set(OBS_RUNTIME ${CMAKE_SOURCE_DIR}/third_party/obs/runtime CACHE PATH "OBS runtime tree")

foreach(req ${OBS_SRC}/libobs/obs.h ${CMAKE_SOURCE_DIR}/third_party/httplib.h)
  if(NOT EXISTS ${req})
    message(FATAL_ERROR "${req} missing. Run scripts/fetch-obs.ps1 first.")
  endif()
endforeach()

add_executable(wolfclip WIN32
  src/main.cpp
  src/app.cpp
  src/settings_dialog.cpp
  src/popover.cpp
  src/ui.cpp
  src/config.cpp
  src/log.cpp
  src/obs_engine.cpp
  src/clip_verify.cpp
  src/screenshot.cpp
  src/preview.cpp
  src/popup.cpp
  src/svg_icon.cpp
  src/clip_scheduler.cpp
  src/trigger_server.cpp
  res/wolfclip.rc
)

# cmake/ holds a stand-in for the generated libobs/obsconfig.h.
# SYSTEM: warnings inside OBS and httplib headers are not ours to fix.
target_include_directories(wolfclip SYSTEM PRIVATE
  ${CMAKE_SOURCE_DIR}/cmake
  ${OBS_SRC}/libobs
  ${CMAKE_SOURCE_DIR}/third_party
)

if(MSVC)
  target_link_directories(wolfclip PRIVATE ${OBS_LIB_DIR})
  target_link_libraries(wolfclip PRIVATE obs)
else()
  # MinGW links straight against the DLL (used for cross-compile checks).
  target_link_libraries(wolfclip PRIVATE ${OBS_RUNTIME}/bin/64bit/obs.dll)
endif()
target_link_libraries(wolfclip PRIVATE ws2_32 comctl32 shell32 ole32 uuid crypt32 winmm advapi32 windowscodecs dwmapi gdiplus)

# Test builds for machines without an AMD GPU (VMs): adds CPU encoders at the
# end of the fallback chain so the save path can be exercised. Never ship this.
option(WOLFCLIP_TEST_CPU_ENCODER "Allow CPU encoders as a last resort (testing only)" OFF)
if(WOLFCLIP_TEST_CPU_ENCODER)
  target_compile_definitions(wolfclip PRIVATE WOLFCLIP_TEST_CPU_ENCODER)
  message(WARNING "WOLFCLIP_TEST_CPU_ENCODER is ON: this build may encode on the CPU. Testing only.")
endif()

target_compile_definitions(wolfclip PRIVATE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 WINVER=0x0A00)

if(MSVC)
  target_compile_options(wolfclip PRIVATE /W4 /permissive- /utf-8 /wd4100 /wd4996)
  # Our .rc embeds the manifest; stop the linker from adding a second one.
  target_link_options(wolfclip PRIVATE /MANIFEST:NO)
  set_property(TARGET wolfclip PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
else()
  target_compile_options(wolfclip PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
  target_link_options(wolfclip PRIVATE -municode -static -static-libgcc -static-libstdc++)
endif()

# Output into an OBS-shaped runtime tree so libobs finds data/libobs and core/<plugin>:
#   <dist>/bin/64bit/wolfclip.exe, obs.dll, libobs-d3d11.dll, obs-ffmpeg-mux.exe, obs-amf-test.exe
#   <dist>/core/{win-capture,win-wasapi,obs-ffmpeg}/
#   <dist>/data/libobs/
set(WOLFCLIP_DIST ${CMAKE_BINARY_DIR}/dist/$<CONFIG>)
set_target_properties(wolfclip PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${WOLFCLIP_DIST}/bin/64bit)

# WolfClip.exe at the top of the dist folder, so people find it straight away.
# It just starts bin/64bit/wolfclip.exe. Static CRT: needs no DLLs.
add_executable(wolfclip_launcher WIN32 src/launcher.cpp res/launcher.rc)
target_compile_definitions(wolfclip_launcher PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
set_target_properties(wolfclip_launcher PROPERTIES
  OUTPUT_NAME WolfClip
  RUNTIME_OUTPUT_DIRECTORY ${WOLFCLIP_DIST}
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_dependencies(wolfclip_launcher wolfclip)
if(MINGW)
  target_link_options(wolfclip_launcher PRIVATE -municode -static)
endif()
target_include_directories(wolfclip PRIVATE ${CMAKE_BINARY_DIR}/generated)
target_include_directories(wolfclip_launcher PRIVATE ${CMAKE_BINARY_DIR}/generated)

# The Visual C++ runtime sits next to the programs, so a fresh PC needs no extra install.
if(MSVC)
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
  include(InstallRequiredSystemLibraries)
  if(NOT CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
    message(FATAL_ERROR "Visual C++ runtime DLLs not found")
  endif()
  add_custom_command(TARGET wolfclip POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} ${WOLFCLIP_DIST}/bin/64bit)
endif()

# The licences travel with the program.
add_custom_command(TARGET wolfclip_launcher POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/LICENSE ${CMAKE_SOURCE_DIR}/THIRD_PARTY.md
    "${CMAKE_SOURCE_DIR}/res/How to start WolfClip.txt" ${WOLFCLIP_DIST}
  VERBATIM)

if(EXISTS ${OBS_RUNTIME}/bin/64bit/obs.dll)
  add_custom_command(TARGET wolfclip POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${OBS_RUNTIME} ${WOLFCLIP_DIST}
    COMMENT "Copying OBS runtime into ${WOLFCLIP_DIST}")
else()
  message(WARNING "OBS runtime not found at ${OBS_RUNTIME}; the exe will not start until it is copied next to it.")
endif()
