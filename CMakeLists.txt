cmake_minimum_required(VERSION 3.17)
project(pbgz VERSION 0.6.0 LANGUAGES C CXX)


set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(PBGZ_WITH_ISAL "Use ISA-L for single-thread gzip and rapidgzip decoding on x86-64" ON)
option(PBGZ_FETCH_ISAL "Fetch ISA-L if no system copy is found" ON)
option(PBGZ_NATIVE "Compile with -march=native (non-portable)" OFF)
option(PBGZ_LTO "Enable interprocedural optimization (dependencies are not LTO)" OFF)
option(PBGZ_SANITIZE "Enable AddressSanitizer/UBSan" OFF)
option(PBGZ_TSAN "Enable ThreadSanitizer" OFF)
option(PBGZ_MIMALLOC "Use mimalloc as the process allocator" OFF)

set(PBGZ_PGO "OFF" CACHE STRING "Profile-guided optimization: OFF, generate, or use")
set(PBGZ_PGO_DIR "${CMAKE_BINARY_DIR}/pgo" CACHE PATH "Directory holding PGO profile data")

if(NOT PBGZ_PGO STREQUAL "OFF")
  if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    message(FATAL_ERROR "PBGZ_PGO currently requires GCC")
  endif()
  if(NOT (PBGZ_PGO STREQUAL "generate") AND NOT (PBGZ_PGO STREQUAL "use"))
    message(FATAL_ERROR "PBGZ_PGO must be OFF, generate, or use")
  endif()
endif()
if(PBGZ_PGO STREQUAL "generate")
  file(MAKE_DIRECTORY "${PBGZ_PGO_DIR}")
endif()

find_package(Threads REQUIRED)

# musl's default thread stack (128 KiB) is too small for rapidgzip's decoder
# workers.  Set a saner default when the platform offers the GNU/musl API.
include(CheckSymbolExists)
set(CMAKE_REQUIRED_DEFINITIONS "-D_GNU_SOURCE")
check_symbol_exists(pthread_setattr_default_np "pthread.h" PBGZ_HAS_PTHREAD_SETATTR_DEFAULT_NP)
unset(CMAKE_REQUIRED_DEFINITIONS)

if(PBGZ_NATIVE)
  include(CheckCCompilerFlag)
  include(CheckCXXCompilerFlag)
  check_c_compiler_flag("-march=native" PBGZ_HAS_MARCH_NATIVE_C)
  check_cxx_compiler_flag("-march=native" PBGZ_HAS_MARCH_NATIVE_CXX)
  if(PBGZ_HAS_MARCH_NATIVE_C)
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -march=native -mtune=native")
  endif()
  if(PBGZ_HAS_MARCH_NATIVE_CXX)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=native -mtune=native")
  endif()
  if(NOT PBGZ_HAS_MARCH_NATIVE_C AND NOT PBGZ_HAS_MARCH_NATIVE_CXX)
    message(STATUS "pbgz: -march=native is not supported; using default tuning")
  endif()
endif()

if(POLICY CMP0169)
  cmake_policy(SET CMP0169 OLD)
endif()
include(FetchContent)

# --- libdeflate -------------------------------------------------------------
set(LIBDEFLATE_BUILD_STATIC_LIB ON CACHE BOOL "" FORCE)
set(LIBDEFLATE_BUILD_SHARED_LIB OFF CACHE BOOL "" FORCE)
set(LIBDEFLATE_BUILD_GZIP OFF CACHE BOOL "" FORCE)
set(LIBDEFLATE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LIBDEFLATE_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(libdeflate
  GIT_REPOSITORY https://github.com/ebiggers/libdeflate.git
  GIT_TAG d168ceba9e89e6db03f463dfb0b05e1cf5dd2cf3)
FetchContent_MakeAvailable(libdeflate)

# --- zlib-ng, zlib-compatible API ------------------------------------------
set(ZLIB_COMPAT ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(WITH_GTEST OFF CACHE BOOL "" FORCE)
set(WITH_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(ZLIB_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
set(ZLIBNG_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(zlibng
  GIT_REPOSITORY https://github.com/zlib-ng/zlib-ng.git
  GIT_TAG 12731092979c6d07f42da27da673a9f6c7b13586)
FetchContent_MakeAvailable(zlibng)

# PGO is limited to zlib-ng.  Applying it to libdeflate regressed compression
# and profiling pbgz itself hurt the latency-sensitive L1 compression path,
# while zlib-ng's decompression paths benefited.
if(PBGZ_PGO STREQUAL "generate")
  target_compile_options(zlib-ng PRIVATE
    -fprofile-generate=${PBGZ_PGO_DIR} -fprofile-update=atomic)
elseif(PBGZ_PGO STREQUAL "use")
  target_compile_options(zlib-ng PRIVATE
    -fprofile-use=${PBGZ_PGO_DIR} -fprofile-correction
    -fprofile-partial-training -Wno-missing-profile)
endif()

# --- rapidgzip headers ------------------------------------------------------
FetchContent_Declare(rapidgzip
  GIT_REPOSITORY https://github.com/mxmlnkn/rapidgzip.git
  GIT_TAG 0c895cbe67a44436d785307a6125ef0eb6d2e3e4
  GIT_SUBMODULES "librapidarchive"
  GIT_SUBMODULES_RECURSE FALSE)
FetchContent_GetProperties(rapidgzip)
if(NOT rapidgzip_POPULATED)
  FetchContent_Populate(rapidgzip)
endif()
set(PBGZ_RAPIDGZIP_SRC "${rapidgzip_SOURCE_DIR}/librapidarchive/src")
if(NOT EXISTS "${PBGZ_RAPIDGZIP_SRC}/rapidgzip/rapidgzip.hpp")
  message(FATAL_ERROR "rapidgzip headers were not fetched correctly")
endif()

configure_file(config/pbgz_version.h.in
               "${CMAKE_CURRENT_BINARY_DIR}/include/pbgz_version.h" @ONLY)

add_executable(pbgz src/pbgz.cpp src/pidb_impl.cpp)

if(PBGZ_HAS_PTHREAD_SETATTR_DEFAULT_NP)
  target_compile_definitions(pbgz PRIVATE PBGZ_HAS_PTHREAD_SETATTR_DEFAULT_NP=1)
endif()

# PGO is applied to zlib-ng only.  Profiling pbgz itself hurt the L1
# compression path (the main thread is latency-sensitive) even though the
# decompression parts benefited.
if(PBGZ_PGO STREQUAL "generate")
  target_link_options(pbgz PRIVATE -fprofile-generate=${PBGZ_PGO_DIR})
endif()

if(PBGZ_SANITIZE AND PBGZ_TSAN)
  message(FATAL_ERROR "PBGZ_SANITIZE and PBGZ_TSAN are mutually exclusive")
endif()

if(PBGZ_SANITIZE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(pbgz PRIVATE
    -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(pbgz PRIVATE -fsanitize=address,undefined)
endif()

if(PBGZ_TSAN AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(pbgz PRIVATE
    -fsanitize=thread -fno-omit-frame-pointer)
  target_link_options(pbgz PRIVATE -fsanitize=thread)
endif()

if(PBGZ_LTO)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT PBGZ_IPO_SUPPORTED OUTPUT PBGZ_IPO_ERROR)
  if(PBGZ_IPO_SUPPORTED)
    set_target_properties(pbgz PROPERTIES INTERPROCEDURAL_OPTIMIZATION TRUE)
  else()
    message(STATUS "pbgz: LTO not supported: ${PBGZ_IPO_ERROR}")
  endif()
endif()
target_include_directories(pbgz PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_BINARY_DIR}/include")
target_include_directories(pbgz SYSTEM PRIVATE
  "${PBGZ_RAPIDGZIP_SRC}"
  "${PBGZ_RAPIDGZIP_SRC}/core"
  "${PBGZ_RAPIDGZIP_SRC}/rapidgzip"
  "${zlibng_BINARY_DIR}"
  "${zlibng_SOURCE_DIR}")
target_link_libraries(pbgz PRIVATE
  Threads::Threads
  libdeflate::libdeflate_static
  zlibstatic
  ${CMAKE_DL_LIBS})
if(UNIX AND NOT APPLE)
  target_link_libraries(pbgz PRIVATE m)
endif()
target_compile_definitions(pbgz PRIVATE PBGZ_VERSION="${PROJECT_VERSION}")

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(pbgz PRIVATE -Wall -Wextra -Wpedantic -fstack-protector-strong -Wformat -Wformat-security)
  target_compile_definitions(pbgz PRIVATE _GLIBCXX_ASSERTIONS)
  if(UNIX AND NOT APPLE)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-fstack-clash-protection" PBGZ_HAS_STACK_CLASH_PROTECTION)
    if(PBGZ_HAS_STACK_CLASH_PROTECTION)
      target_compile_options(pbgz PRIVATE -fstack-clash-protection)
    endif()
    if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
      target_compile_options(pbgz PRIVATE -U_FORTIFY_SOURCE)
      target_compile_definitions(pbgz PRIVATE _FORTIFY_SOURCE=2)
    endif()
    target_link_options(pbgz PRIVATE -Wl,-z,relro,-z,now)
  endif()
endif()

# Build a position-independent executable when the platform supports it.
include(CheckPIESupported)
check_pie_supported()
set_target_properties(pbgz PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag("-fconstexpr-ops-limit=67108864" PBGZ_HAS_CONSTEXPR_OPS_LIMIT)
  if(PBGZ_HAS_CONSTEXPR_OPS_LIMIT)
    target_compile_options(pbgz PRIVATE -fconstexpr-ops-limit=67108864)
  else()
    check_cxx_compiler_flag("-fconstexpr-steps=67108864" PBGZ_HAS_CONSTEXPR_STEPS)
    if(PBGZ_HAS_CONSTEXPR_STEPS)
      target_compile_options(pbgz PRIVATE -fconstexpr-steps=67108864)
    endif()
  endif()
endif()

# ISA-L is x86-only.  Prefer a system copy; optionally fetch it.  It is never
# vendored in the source tree.
if(PBGZ_WITH_ISAL)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
    find_path(PBGZ_ISAL_INCLUDE_DIR igzip_lib.h)
    find_library(PBGZ_ISAL_LIBRARY isal)
    if(PBGZ_ISAL_INCLUDE_DIR AND PBGZ_ISAL_LIBRARY)
      # rapidgzip needs ISA-L's stopping-point API, which is not in every
      # upstream/system ISA-L copy.
      file(READ "${PBGZ_ISAL_INCLUDE_DIR}/igzip_lib.h" _pbgz_isal_header)
      if(NOT _pbgz_isal_header MATCHES "points_to_stop_at")
        message(STATUS "pbgz: system ISA-L lacks rapidgzip stopping-point support; ignoring it")
        set(PBGZ_ISAL_INCLUDE_DIR "")
        set(PBGZ_ISAL_LIBRARY "")
      endif()
    endif()
    if(PBGZ_ISAL_INCLUDE_DIR AND PBGZ_ISAL_LIBRARY)
      target_compile_definitions(pbgz PRIVATE LIBRAPIDARCHIVE_WITH_ISAL PBGZ_WITH_ISAL)
      target_include_directories(pbgz SYSTEM PRIVATE "${PBGZ_ISAL_INCLUDE_DIR}")
      target_link_libraries(pbgz PRIVATE "${PBGZ_ISAL_LIBRARY}")
      message(STATUS "pbgz: using system ISA-L")
    elseif(PBGZ_FETCH_ISAL)
      find_program(PBGZ_NASM nasm)
      if(PBGZ_NASM)
        set(ISAL_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(ISAL_BUILD_PERF_TESTS OFF CACHE BOOL "" FORCE)
        set(ISAL_BUILD_ISAL_SHIM OFF CACHE BOOL "" FORCE)
        set(ISAL_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(isal
          GIT_REPOSITORY https://github.com/mxmlnkn/isa-l.git
          GIT_TAG 63bb128a3254ba05ec8b7b5abf19615b14a0436a)
        FetchContent_MakeAvailable(isal)
        target_compile_definitions(pbgz PRIVATE LIBRAPIDARCHIVE_WITH_ISAL PBGZ_WITH_ISAL)
        target_include_directories(pbgz SYSTEM PRIVATE "${isal_SOURCE_DIR}/include")
        target_link_libraries(pbgz PRIVATE isal)
        message(STATUS "pbgz: fetched ISA-L")
      else()
        message(WARNING "pbgz: nasm not found; disabling ISA-L and using zlib-ng")
      endif()
    else()
      message(STATUS "pbgz: ISA-L not found; using zlib-ng")
    endif()
  else()
    message(STATUS "pbgz: ISA-L disabled on ${CMAKE_SYSTEM_PROCESSOR}; using zlib-ng")
  endif()
else()
  message(STATUS "pbgz: ISA-L disabled by PBGZ_WITH_ISAL=OFF")
endif()

if(PBGZ_MIMALLOC)
  set(MI_BUILD_SHARED OFF CACHE BOOL "" FORCE)
  set(MI_BUILD_STATIC ON CACHE BOOL "" FORCE)
  set(MI_BUILD_OBJECT OFF CACHE BOOL "" FORCE)
  set(MI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(MI_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
  set(MI_OVERRIDE ON CACHE BOOL "" FORCE)
  set(MI_OVERRIDE_CXX ON CACHE BOOL "" FORCE)
  FetchContent_Declare(mimalloc
    GIT_REPOSITORY https://github.com/microsoft/mimalloc.git
    GIT_TAG a959ed113802407dfc01bc6a53a5a60fc6ec6f54)
  FetchContent_MakeAvailable(mimalloc)
  target_link_libraries(pbgz PRIVATE mimalloc-static)
endif()

include(GNUInstallDirs)
install(TARGETS pbgz RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT pbgz)
install(FILES README.md LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR} COMPONENT pbgz)
install(DIRECTORY docs/ DESTINATION ${CMAKE_INSTALL_DOCDIR}/docs COMPONENT pbgz)
