cmake_minimum_required(VERSION 3.25)
project(hl7engine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)  # for clangd / clang-tidy

option(HL7_SANITIZE "Build with AddressSanitizer + UndefinedBehaviorSanitizer" ON)
option(HL7_WERROR "Treat compiler warnings as errors (CI turns this on)" OFF)
option(HL7_CLANG_TIDY "Run clang-tidy on project sources while compiling" OFF)
option(HL7_FUZZ "Build libFuzzer targets (needs LLVM clang, not Apple clang)" OFF)

if(HL7_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

# Dependencies are downloaded at configure time. SYSTEM keeps their warnings out of our build.
include(FetchContent)
FetchContent_Declare(googletest SYSTEM
  URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz)
FetchContent_Declare(json SYSTEM
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
FetchContent_MakeAvailable(googletest json)

set(HL7_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
if(HL7_WERROR)
  list(APPEND HL7_WARNINGS -Werror)
endif()

if(HL7_CLANG_TIDY)
  find_program(CLANG_TIDY_EXE NAMES clang-tidy REQUIRED)
endif()

function(hl7_defaults target)
  target_compile_options(${target} PRIVATE ${HL7_WARNINGS})
  if(HL7_CLANG_TIDY)
    set_target_properties(${target} PROPERTIES CXX_CLANG_TIDY ${CLANG_TIDY_EXE})
  endif()
endfunction()

# Everything except main() lives in a library so tests and fuzzers can link it.
add_library(hl7engine_core
  src/ack.cpp
  src/durable_sync.cpp
  src/journal.cpp
  src/mllp.cpp
  src/msh.cpp)
target_include_directories(hl7engine_core PUBLIC include)
target_link_libraries(hl7engine_core PUBLIC nlohmann_json::nlohmann_json)
hl7_defaults(hl7engine_core)

add_executable(hl7-engine src/main.cpp)
target_link_libraries(hl7-engine PRIVATE hl7engine_core)
target_compile_definitions(hl7-engine PRIVATE HL7ENGINE_VERSION="${PROJECT_VERSION}")
hl7_defaults(hl7-engine)

enable_testing()
add_executable(hl7engine_tests
  tests/ack_test.cpp
  tests/journal_test.cpp
  tests/mllp_test.cpp
  tests/msh_test.cpp
  tests/server_test.cpp)
target_link_libraries(hl7engine_tests PRIVATE hl7engine_core GTest::gtest_main)
target_compile_options(hl7engine_tests PRIVATE ${HL7_WARNINGS})  # no clang-tidy on test macros
# server_test.cpp starts the real program.
add_dependencies(hl7engine_tests hl7-engine)
target_compile_definitions(hl7engine_tests PRIVATE HL7_ENGINE_PATH="$<TARGET_FILE:hl7-engine>")
include(GoogleTest)
gtest_discover_tests(hl7engine_tests)

# TODO(#1): needs write_all.hpp and a movable UniqueFd. Until then ctest reports it as NOT_BUILT.
# When they exist, delete this target and add tests/io_test.cpp to hl7engine_tests.
add_executable(hl7engine_io_tests EXCLUDE_FROM_ALL tests/io_test.cpp)
target_link_libraries(hl7engine_io_tests PRIVATE hl7engine_core GTest::gtest_main)
target_compile_options(hl7engine_io_tests PRIVATE ${HL7_WARNINGS})
gtest_discover_tests(hl7engine_io_tests)

if(HL7_FUZZ)
  add_executable(fuzz_frame_decoder fuzz/fuzz_frame_decoder.cpp)
  target_link_libraries(fuzz_frame_decoder PRIVATE hl7engine_core)
  target_compile_options(fuzz_frame_decoder PRIVATE -fsanitize=fuzzer)
  target_link_options(fuzz_frame_decoder PRIVATE -fsanitize=fuzzer)
endif()
