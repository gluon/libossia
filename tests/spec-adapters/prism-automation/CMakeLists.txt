# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#
# PRISM Automation: the client frames of spec/ replayed against the engine of
# the plugin (prism::automation::Hub) by the runner of this repository,
# tests/Network/SpecFramesTest.cpp, as it is. Not part of the build of this
# repository: built from a checkout of the plugin, PA_ROOT.
#   cmake -S <this folder> -B <build> -G Ninja -DCMAKE_BUILD_TYPE=Release -DPA_ROOT=<plugin>
# The library is that of the plugin, PA_ROOT/third_party/libossia; the runner is
# that of the repository holding this folder. When they are two trees, the
# configure says so.
cmake_minimum_required(VERSION 3.25)
project(pa_spec_frames C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT PA_ROOT OR NOT EXISTS "${PA_ROOT}/engine/include/prism/automation/hub.hpp")
  message(FATAL_ERROR "PA_ROOT: a checkout of the plugin")
endif()
get_filename_component(LIBOSSIA "${CMAKE_CURRENT_SOURCE_DIR}/../../.." REALPATH)
get_filename_component(PA_LIBOSSIA "${PA_ROOT}/third_party/libossia" REALPATH)
if(NOT LIBOSSIA STREQUAL PA_LIBOSSIA)
  message(WARNING "the runner is that of ${LIBOSSIA}, the library that of ${PA_LIBOSSIA}")
endif()

set(PA_BUILD_PLUGINS OFF CACHE BOOL "" FORCE)
set(PA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${PA_ROOT}" pa EXCLUDE_FROM_ALL)

# Catch2 at the commit this repository pins: its submodule, which submodules.sh
# leaves out (git -C <libossia> submodule update --init 3rdparty/Catch2), or
# another copy of the same version
set(PA_SPEC_CATCH2 "${LIBOSSIA}/3rdparty/Catch2" CACHE PATH "Catch2 v3")
if(NOT EXISTS "${PA_SPEC_CATCH2}/CMakeLists.txt")
  message(FATAL_ERROR "no Catch2 in ${PA_SPEC_CATCH2}: git -C ${LIBOSSIA} submodule update --init 3rdparty/Catch2, or -DPA_SPEC_CATCH2=<folder>")
endif()
set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
set(CATCH_INSTALL_EXTRAS OFF CACHE BOOL "" FORCE)
set(CATCH_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${PA_SPEC_CATCH2}" catch2 EXCLUDE_FROM_ALL)

set(RUNNER "${LIBOSSIA}/tests/Network/SpecFramesTest.cpp")
file(SHA256 "${RUNNER}" runner_sum)
message(STATUS "runner ${RUNNER}, SHA-256 ${runner_sum}")

add_executable(pa_spec_frames harness.cpp)
target_include_directories(pa_spec_frames PRIVATE "${LIBOSSIA}/tests/Network" "${LIBOSSIA}/tests/catch")
target_link_libraries(pa_spec_frames PRIVATE pa_engine pa_core ossia Catch2::Catch2WithMain)
target_compile_definitions(pa_spec_frames PRIVATE PA_SPEC_RUNNER_SHA256="${runner_sum}")
# As ossia_add_test of this repository (cmake/OssiaOptions.cmake) builds a test
if(APPLE)
  target_compile_definitions(pa_spec_frames PRIVATE CATCH_CONFIG_NO_CPP17_UNCAUGHT_EXCEPTIONS)
endif()
