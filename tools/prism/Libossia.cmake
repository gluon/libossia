# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

# libossia, the OSCQuery engine, as a static library with hidden symbols, for
# a product that holds this repository as a submodule. Only what an OSCQuery
# client or server needs is built. The product includes this file from its
# submodule, so that the tag of the submodule pins both libossia and the way
# it is built:
#
#   include(third_party/libossia/tools/prism/Libossia.cmake)
#
# Another libossia source tree can be given, to build the product on another
# release, as the LGPL-3.0 allows of a static link, or to measure one:
#
#   cmake -DPRISM_LIBOSSIA_DIR=<folder> ...
#
# By default, the tree that holds this file. The file sets
# PRISM_LIBOSSIA_VERSION and PRISM_LIBOSSIA_COMMIT, for the product to write
# in its binary. They come from git in a checkout of its own. Otherwise, for
# the default tree only, they come from the file <tree>.version beside it:
# third_party/libossia.version, where the release of a product writes
# "<version> <commit>", since its source archive has no git metadata. With
# neither, both are "unknown", with a warning.

# Boost, headers only. libossia would otherwise take whatever Boost the build
# machine has, or download one without checking it: this one is pinned by its
# hash, the same archive the releases of libossia are built with.
set(PRISM_LIBOSSIA_BOOST_VERSION "boost_1_90_0")
set(PRISM_LIBOSSIA_BOOST_URL "https://github.com/ossia/sdk/releases/download/sdk31/${PRISM_LIBOSSIA_BOOST_VERSION}.tar.gz")
set(PRISM_LIBOSSIA_BOOST_SHA256 "3cf300cbe2dd1b6a536b733f62c1058e9fe91b1300692e89fdb017f505901c2c")
set(PRISM_LIBOSSIA_BOOST_PARENT "${CMAKE_BINARY_DIR}/_deps")
set(PRISM_LIBOSSIA_BOOST_ROOT "${PRISM_LIBOSSIA_BOOST_PARENT}/${PRISM_LIBOSSIA_BOOST_VERSION}")
if(NOT EXISTS "${PRISM_LIBOSSIA_BOOST_ROOT}/boost/version.hpp")
  message(STATUS "Downloading ${PRISM_LIBOSSIA_BOOST_VERSION}")
  file(DOWNLOAD "${PRISM_LIBOSSIA_BOOST_URL}" "${PRISM_LIBOSSIA_BOOST_PARENT}/${PRISM_LIBOSSIA_BOOST_VERSION}.tar.gz"
       EXPECTED_HASH SHA256=${PRISM_LIBOSSIA_BOOST_SHA256} TLS_VERIFY ON)
  file(ARCHIVE_EXTRACT INPUT "${PRISM_LIBOSSIA_BOOST_PARENT}/${PRISM_LIBOSSIA_BOOST_VERSION}.tar.gz"
       DESTINATION "${PRISM_LIBOSSIA_BOOST_PARENT}")
  if(NOT EXISTS "${PRISM_LIBOSSIA_BOOST_ROOT}/boost/version.hpp")
    message(FATAL_ERROR "The Boost archive does not hold ${PRISM_LIBOSSIA_BOOST_VERSION}/boost/version.hpp")
  endif()
endif()
set(BOOST_ROOT "${PRISM_LIBOSSIA_BOOST_ROOT}" CACHE PATH "" FORCE)
set(Boost_NO_SYSTEM_PATHS ON CACHE BOOL "" FORCE)
set(Boost_NO_BOOST_CMAKE ON CACHE BOOL "" FORCE)

set(OSSIA_SUBMODULE_AUTOUPDATE OFF CACHE BOOL "" FORCE)  # the submodules are pinned (tools/prism/submodules.sh)
set(OSSIA_STATIC ON CACHE BOOL "" FORCE)
set(OSSIA_HIDE_ALL_SYMBOLS ON CACHE BOOL "" FORCE)
set(OSSIA_NO_INSTALL ON CACHE BOOL "" FORCE)
set(OSSIA_OVERRIDE_PROTOCOLS "OSCQUERY" CACHE STRING "" FORCE)
set(OSSIA_DNSSD ON CACHE BOOL "" FORCE)
foreach(off DATAFLOW EDITOR GFX PCH QT C CPP EXAMPLES TESTING PD MAX PYTHON UNITY3D JAVA QML NODEJS
            ENABLE_JACK ENABLE_PORTAUDIO ENABLE_PIPEWIRE ENABLE_RUBBERBAND ENABLE_LIBSAMPLERATE
            ENABLE_SDL ENABLE_FFT ENABLE_KFR OSX_FAT_LIBRARIES)
  set(OSSIA_${off} OFF CACHE BOOL "" FORCE)
endforeach()

# The tree: the one given, or the one that holds this file. A normal variable,
# so that a product that gives none keeps the cache it had.
get_filename_component(prism_libossia_own "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
if(NOT PRISM_LIBOSSIA_DIR)
  set(PRISM_LIBOSSIA_DIR "${prism_libossia_own}")
endif()

# Its version. Only a checkout of its own: git in an unpacked archive would
# answer for the repository around it.
unset(PRISM_LIBOSSIA_VERSION)
unset(PRISM_LIBOSSIA_COMMIT)
if(EXISTS "${PRISM_LIBOSSIA_DIR}/.git")
  execute_process(COMMAND git describe --tags --always --dirty
                  WORKING_DIRECTORY "${PRISM_LIBOSSIA_DIR}"
                  OUTPUT_VARIABLE PRISM_LIBOSSIA_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  execute_process(COMMAND git rev-parse HEAD
                  WORKING_DIRECTORY "${PRISM_LIBOSSIA_DIR}"
                  OUTPUT_VARIABLE PRISM_LIBOSSIA_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
if(NOT PRISM_LIBOSSIA_COMMIT AND PRISM_LIBOSSIA_DIR STREQUAL prism_libossia_own
   AND EXISTS "${prism_libossia_own}.version")
  file(STRINGS "${prism_libossia_own}.version" prism_libossia_line LIMIT_COUNT 1)
  separate_arguments(prism_libossia_line)
  list(GET prism_libossia_line 0 PRISM_LIBOSSIA_VERSION)
  list(GET prism_libossia_line 1 PRISM_LIBOSSIA_COMMIT)
endif()
# Another libossia, unpacked from an archive, builds as well: its version is
# then written in the binary as unknown.
if(NOT PRISM_LIBOSSIA_COMMIT)
  message(WARNING "No version for libossia in ${PRISM_LIBOSSIA_DIR}: neither a git checkout of its own nor ${prism_libossia_own}.version")
  set(PRISM_LIBOSSIA_VERSION "unknown")
  set(PRISM_LIBOSSIA_COMMIT "unknown")
endif()
message(STATUS "libossia ${PRISM_LIBOSSIA_VERSION} (${PRISM_LIBOSSIA_COMMIT}) in ${PRISM_LIBOSSIA_DIR}")

add_subdirectory("${PRISM_LIBOSSIA_DIR}" libossia EXCLUDE_FROM_ALL)
