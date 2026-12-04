cmake_minimum_required(VERSION 3.25)

# Blackout runs BLACK (2006, original Xbox) by translating its code at run time with bJIT.
project(Blackout VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Executables must be position independent so that they load above the title's addresses.
include(CheckPIESupported)
check_pie_supported()

foreach(submodule bJIT bKRNL)
    if(NOT EXISTS "${PROJECT_SOURCE_DIR}/vendor/${submodule}/CMakeLists.txt")
        message(FATAL_ERROR "Missing vendor/${submodule}. Run: git submodule update --init")
    endif()
endforeach()
# bJIT comes first, so that bKRNL builds on the same recompiler instead of its own copy.
add_subdirectory(vendor/bJIT EXCLUDE_FROM_ALL)
add_subdirectory(vendor/bKRNL EXCLUDE_FROM_ALL)

enable_testing()

add_executable(Blackout src/Main.cpp)
target_compile_features(Blackout PRIVATE cxx_std_23)
target_link_libraries(Blackout PRIVATE bJIT::bJIT bKRNL::bKRNL)
target_compile_definitions(Blackout PRIVATE BLACKOUT_VERSION="${PROJECT_VERSION}")
set_target_properties(Blackout PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(Blackout PRIVATE /W4 /permissive-)
else()
    target_compile_options(Blackout PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_test(NAME blackout-smoke COMMAND Blackout --version)

find_program(BLACKOUT_BASH NAMES bash)
if(BLACKOUT_BASH)
    add_test(NAME format COMMAND "${BLACKOUT_BASH}" tools/format.sh --check WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
    set_tests_properties(format PROPERTIES LABELS format)
endif()
