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

if(HL7_FUZZ)
  add_compile_options(-fsanitize=fuzzer-no-link)  # lets the fuzzer see which code its input reaches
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
  src/escape.cpp
  src/journal.cpp
  src/message.cpp
  src/mllp.cpp
  src/msh.cpp
  src/write_all.cpp)
target_include_directories(hl7engine_core PUBLIC include)
target_link_libraries(hl7engine_core PUBLIC nlohmann_json::nlohmann_json)
hl7_defaults(hl7engine_core)

add_executable(hl7-engine src/main.cpp)
target_link_libraries(hl7-engine PRIVATE hl7engine_core)
target_compile_definitions(hl7-engine PRIVATE HL7ENGINE_VERSION="${PROJECT_VERSION}")
hl7_defaults(hl7-engine)

add_executable(hl7-print src/print_main.cpp)
target_link_libraries(hl7-print PRIVATE hl7engine_core)
hl7_defaults(hl7-print)

enable_testing()
add_executable(hl7engine_tests
  tests/ack_test.cpp
  tests/escape_test.cpp
  tests/io_test.cpp
  tests/journal_test.cpp
  tests/message_test.cpp
  tests/mllp_test.cpp
  tests/msh_test.cpp
  tests/print_test.cpp
  tests/server_test.cpp)
target_link_libraries(hl7engine_tests PRIVATE hl7engine_core GTest::gtest_main)
target_compile_options(hl7engine_tests PRIVATE ${HL7_WARNINGS})  # no clang-tidy on test macros
# server_test.cpp and print_test.cpp start the real programs.
add_dependencies(hl7engine_tests hl7-engine hl7-print)
target_compile_definitions(hl7engine_tests PRIVATE
  HL7_ENGINE_PATH="$<TARGET_FILE:hl7-engine>"
  HL7_PRINT_PATH="$<TARGET_FILE:hl7-print>")
include(GoogleTest)
gtest_discover_tests(hl7engine_tests)

if(HL7_FUZZ)
  foreach(target fuzz_frame_decoder fuzz_message)
    add_executable(${target} fuzz/${target}.cpp)
    target_link_libraries(${target} PRIVATE hl7engine_core)
    target_compile_options(${target} PRIVATE -fsanitize=fuzzer)
    target_link_options(${target} PRIVATE -fsanitize=fuzzer)
  endforeach()
endif()
