cmake_minimum_required(VERSION 3.16)
project(cfgdiff VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CFGDIFF_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(CFGDIFF_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

# Disassembler and CFG recovery from x64dis. -DFETCHCONTENT_SOURCE_DIR_X64DIS=<dir> uses a local copy.
include(FetchContent)
FetchContent_Declare(x64dis
  GIT_REPOSITORY https://github.com/aitanibadova-commits/x64dis.git
  GIT_TAG v1.1.0)
FetchContent_MakeAvailable(x64dis)

add_library(cfgdiff src/program.cpp src/matcher.cpp)
target_include_directories(cfgdiff PUBLIC include)
target_link_libraries(cfgdiff PUBLIC x64dis::x64dis)
target_compile_options(cfgdiff PRIVATE -Wall -Wextra -Wshadow)

add_executable(cfgdiff-cli tools/main.cpp)
set_target_properties(cfgdiff-cli PROPERTIES OUTPUT_NAME cfgdiff)
target_link_libraries(cfgdiff-cli PRIVATE cfgdiff)

add_executable(cfgdiff-eval tools/evaluate.cpp)
target_link_libraries(cfgdiff-eval PRIVATE cfgdiff)

# Test fixtures: two versions of the sample program, built with this project's C compiler,
# with and without symbols.
set(FIX ${CMAKE_CURRENT_BINARY_DIR}/fixtures)
foreach(v 1 2)
  add_custom_command(
    OUTPUT ${FIX}/server_v${v} ${FIX}/server_v${v}.stripped
    COMMAND ${CMAKE_COMMAND} -E make_directory ${FIX}
    COMMAND ${CMAKE_C_COMPILER} -O2 -fno-inline-small-functions -o ${FIX}/server_v${v} ${CMAKE_CURRENT_SOURCE_DIR}/examples/server_v${v}.c
    COMMAND ${CMAKE_COMMAND} -E copy ${FIX}/server_v${v} ${FIX}/server_v${v}.stripped
    COMMAND strip ${FIX}/server_v${v}.stripped
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/examples/server_v${v}.c)
endforeach()
add_custom_target(fixtures DEPENDS ${FIX}/server_v1 ${FIX}/server_v2 ${FIX}/server_v1.stripped ${FIX}/server_v2.stripped)

# the same programs as Windows executables, when MinGW-w64 is installed
find_program(MINGW_CC x86_64-w64-mingw32-gcc)
find_program(MINGW_STRIP x86_64-w64-mingw32-strip)
if(MINGW_CC AND MINGW_STRIP)
  foreach(v 1 2)
    add_custom_command(
      OUTPUT ${FIX}/server_v${v}.exe ${FIX}/server_v${v}.stripped.exe
      COMMAND ${CMAKE_COMMAND} -E make_directory ${FIX}
      COMMAND ${MINGW_CC} -O2 -fno-inline-small-functions -o ${FIX}/server_v${v}.exe ${CMAKE_CURRENT_SOURCE_DIR}/examples/server_v${v}.c
      COMMAND ${CMAKE_COMMAND} -E copy ${FIX}/server_v${v}.exe ${FIX}/server_v${v}.stripped.exe
      COMMAND ${MINGW_STRIP} ${FIX}/server_v${v}.stripped.exe
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/examples/server_v${v}.c)
  endforeach()
  add_custom_target(pe-fixtures DEPENDS ${FIX}/server_v1.exe ${FIX}/server_v2.exe ${FIX}/server_v1.stripped.exe ${FIX}/server_v2.stripped.exe)
  set(CFGDIFF_HAVE_PE ON)
endif()

enable_testing()
add_executable(cfgdiff-tests tests/test_main.cpp tests/test_cfgdiff.cpp)
target_link_libraries(cfgdiff-tests PRIVATE cfgdiff)
target_compile_definitions(cfgdiff-tests PRIVATE CFGDIFF_FIXTURES="${FIX}")
add_dependencies(cfgdiff-tests fixtures)
if(CFGDIFF_HAVE_PE)
  add_dependencies(cfgdiff-tests pe-fixtures)
  target_compile_definitions(cfgdiff-tests PRIVATE CFGDIFF_PE=1)
endif()
add_test(NAME cfgdiff-tests COMMAND cfgdiff-tests)
