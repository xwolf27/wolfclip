cmake_minimum_required(VERSION 3.24)
project(wolfclip LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(OBS_SRC  ${CMAKE_SOURCE_DIR}/third_party/obs/src)   # cloned OBS source (headers)
set(OBS_LIB  ${CMAKE_SOURCE_DIR}/third_party/obs/lib)   # obs.lib import library

add_executable(wolfclip
  src/main.cpp
  src/obs_engine.cpp
  src/trigger_server.cpp
)

target_include_directories(wolfclip PRIVATE
  ${OBS_SRC}/libobs
  ${CMAKE_SOURCE_DIR}/third_party
)

target_link_directories(wolfclip PRIVATE ${OBS_LIB})
target_link_libraries(wolfclip PRIVATE obs ws2_32)

# Output into an OBS-shaped runtime tree so libobs finds plugins/data.
set_target_properties(wolfclip PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/Release/bin/64bit
  RUNTIME_OUTPUT_DIRECTORY_DEBUG   ${CMAKE_BINARY_DIR}/Debug/bin/64bit
)

if(MSVC)
  target_compile_options(wolfclip PRIVATE /W4 /permissive-)
  target_compile_definitions(wolfclip PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
