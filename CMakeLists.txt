# Black (original Xbox), statically recompiled

cmake_minimum_required(VERSION 3.25)
project(black LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# the SDK: sdk/ here, a checkout beside this repository, else downloaded
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/sdk/cmake/XbeRecomp.cmake)
    set(SDK ${CMAKE_CURRENT_SOURCE_DIR}/sdk)
elseif(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../XboxXBE-Recomp/cmake/XbeRecomp.cmake)
    set(SDK ${CMAKE_CURRENT_SOURCE_DIR}/../XboxXBE-Recomp)
else()
    include(FetchContent)
    # The game's GPU overrides implement this SDK revision's interface.
    FetchContent_Declare(xbe_sdk GIT_REPOSITORY https://github.com/TGP482/XboxXBE-Recomp.git
                        GIT_TAG 91146ff6e2a218b19c1109dc665d06020472ab57)
    FetchContent_MakeAvailable(xbe_sdk)
    set(SDK ${xbe_sdk_SOURCE_DIR})
endif()
# Keep the host/target build orchestration here; the SDK supplies runtime and tool sources.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/XbeRecomp.cmake)
# src/sound, src/d3d, src/audio, src/app/game_code.cpp and src/common/game_files.cpp replace the SDK ones
list(FILTER XBE_RUNTIME_SOURCES EXCLUDE REGEX "/(xdk/dsound|xdk/d3d8|gpu/texturedumper|gpu/d3d12|gpu/render_thread|audio/xaudio2|app/game_code|app/game_files|app/settings)\\.cpp$")

file(GLOB XBE_HOST_SOURCES CONFIGURE_DEPENDS src/*/*.cpp src/common/input/*.cpp src/mods/*/*.cpp)
list(FILTER XBE_HOST_SOURCES EXCLUDE REGEX "/src/game/")
# gyro aiming and the compiler window read the controllers through SDL
set_source_files_properties(src/common/controller.cpp src/common/ControllerSensors.cpp src/app/game_code.cpp
                            PROPERTIES INCLUDE_DIRECTORIES "${sdl3_SOURCE_DIR}/include")

# partitions as config/game.toml sets them
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS config/game.toml)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/config/game.toml)
    file(STRINGS config/game.toml GAME_PARTITIONS REGEX "^partitions *=")
    string(REGEX MATCH "[0-9]+" GAME_PARTITIONS "${GAME_PARTITIONS}")
endif()
if(NOT GAME_PARTITIONS)
    set(GAME_PARTITIONS 8)
endif()

set_source_files_properties("${SDK}/runtime/app/main.cpp" PROPERTIES COMPILE_DEFINITIONS "wWinMain=BlackoutGameMain")
add_xbe_image(Black default.xbe game.toml ${GAME_PARTITIONS} game)

option(BLACK_ENABLE_DEBUG_TOOLS "Enable flight, spawning, level selection and test boot" ON)
if(NOT BLACK_ENABLE_DEBUG_TOOLS)
    target_compile_definitions(Black PRIVATE BLACK_DISABLE_DEBUG_TOOLS=1)
endif()
option(BLACK_ENABLE_LTO "Enable link-time optimization for Release builds" OFF)
if(BLACK_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT BLACK_IPO_SUPPORTED OUTPUT BLACK_IPO_ERROR LANGUAGES CXX)
    if(NOT BLACK_IPO_SUPPORTED)
        message(FATAL_ERROR "LTO unavailable: ${BLACK_IPO_ERROR}")
    endif()
    set_property(TARGET Black Black_code PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
endif()

# build_info.h for the version resource, rewritten only when the commit changes
find_package(Git QUIET)
set(BUILD_INFO ${CMAKE_CURRENT_BINARY_DIR}/build_info.h)
add_custom_target(build_info
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR} -DOUT=${BUILD_INFO} -DGIT=${GIT_EXECUTABLE}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_info.cmake
    BYPRODUCTS ${BUILD_INFO}
    VERBATIM)
# version.rc also embeds src/common/europe.patch
set_source_files_properties(src/common/version.rc PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR};${CMAKE_CURRENT_SOURCE_DIR}/src/common"
    OBJECT_DEPENDS "${BUILD_INFO};${CMAKE_CURRENT_SOURCE_DIR}/src/common/europe.patch;${CMAKE_CURRENT_SOURCE_DIR}/src/common/prompt_art.bin")
target_sources(Black PRIVATE src/common/version.rc)
add_dependencies(Black build_info)
set_target_properties(Black PROPERTIES OUTPUT_NAME BLACK)


FetchContent_Declare(safetyhook GIT_REPOSITORY https://github.com/cursey/safetyhook.git
                     GIT_TAG c3f3f306a0f12d1811c0b713ad2ed2a8ddc6cf55)
FetchContent_Declare(semver GIT_REPOSITORY https://github.com/z4kn4fein/cpp-semver.git
                     GIT_TAG 48ba35ebe3588906d623739e760de2b3529e97af)
FetchContent_Declare(miniz GIT_REPOSITORY https://github.com/richgel999/miniz.git
                     GIT_TAG d10b03cc73475af673df40f06e5cefd1d5f940d9)
FetchContent_MakeAvailable(safetyhook semver miniz)
target_link_libraries(Black PRIVATE semver)
target_include_directories(Black PRIVATE include "${CMAKE_CURRENT_BINARY_DIR}")
set_source_files_properties(src/mods/lifecycle/RuntimeCandidates.cpp PROPERTIES INCLUDE_DIRECTORIES "${tomlplusplus_SOURCE_DIR}/vendor")

set(mod_symbols "${CMAKE_CURRENT_BINARY_DIR}/mod_symbols.inc")
add_custom_command(OUTPUT "${mod_symbols}"
    COMMAND ${CMAKE_COMMAND} "-DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/generated/game/image_symbols.h"
            "-DOUTPUT=${mod_symbols}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ModSymbols.cmake"
    DEPENDS generated/game/image_symbols.h cmake/ModSymbols.cmake VERBATIM)
target_sources(Black PRIVATE "${mod_symbols}")

set(mod_sdk "${CMAKE_CURRENT_BINARY_DIR}/mod-sdk")
configure_file("${SDK}/runtime/cpu/x86_context.h" "${mod_sdk}/include/blackout/Context.hpp" COPYONLY)
configure_file("${safetyhook_SOURCE_DIR}/LICENSE" "${mod_sdk}/licenses/SafetyHook.txt" COPYONLY)
configure_file("${semver_SOURCE_DIR}/LICENSE" "${mod_sdk}/licenses/cpp-semver.txt" COPYONLY)
configure_file(docs/native-mods.md "${mod_sdk}/README.md" COPYONLY)
file(GLOB public_headers CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/include/blackout/*.hpp")
foreach(header IN LISTS public_headers)
    get_filename_component(filename "${header}" NAME)
    configure_file("${header}" "${mod_sdk}/include/blackout/${filename}" COPYONLY)
endforeach()
install(FILES ${public_headers} "${mod_sdk}/include/blackout/Context.hpp"
    DESTINATION mod-sdk/include/blackout COMPONENT BlackoutPackages)
install(FILES "${miniz_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME miniz.txt COMPONENT BlackoutPackages)
install(FILES "${mod_sdk}/licenses/SafetyHook.txt" "${mod_sdk}/licenses/cpp-semver.txt"
    DESTINATION mod-sdk/licenses COMPONENT BlackoutPackages)
install(FILES "${mod_sdk}/README.md" DESTINATION mod-sdk COMPONENT BlackoutPackages)

set(BLACKOUT_PACKAGES_DIR "${PROJECT_SOURCE_DIR}/packages" CACHE PATH "Directory containing Blackout package repositories")
include(cmake/BlackoutPackages.cmake)
add_custom_target(blackout-release
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/release.py"
        "${CMAKE_COMMAND}" "${CMAKE_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/BLACK-XBERecomp.zip"
    DEPENDS Black xbe_recomp
    VERBATIM)
file(GLOB package_manifests CONFIGURE_DEPENDS "${BLACKOUT_PACKAGES_DIR}/blackout-*/mod.json")
set(BLACKOUT_BUNDLED_MODS "default" CACHE STRING "Release bundle: default, a semicolon-separated list of module IDs, or empty to supply runtime packages separately")
set(bundle_selection "${BLACKOUT_BUNDLED_MODS}")
if(bundle_selection STREQUAL "default")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/config/bundled-mods.txt")
    file(STRINGS "${PROJECT_SOURCE_DIR}/config/bundled-mods.txt" bundle_selection)
    foreach(package IN LISTS bundle_selection)
        if(NOT EXISTS "${BLACKOUT_PACKAGES_DIR}/${package}/mod.json")
            # Building the base game never requires separate module checkouts.
            message(STATUS "Default release bundle unavailable: missing ${package}. Building the host independently.")
            install(CODE "message(FATAL_ERROR \"Default release bundle requires ${package}. Provide the module sources or configure -DBLACKOUT_BUNDLED_MODS= to provide runtime packages separately.\")" COMPONENT BlackoutPackages)
            set(bundle_selection "")
            break()
        endif()
    endforeach()
endif()
set(bundled_packages "")
if(bundle_selection)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${package_manifests} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/bundled_mods.py")
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/bundled_mods.py"
            --select ${bundle_selection} --manifests ${package_manifests}
        OUTPUT_VARIABLE bundled_packages OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
endif()
foreach(manifest IN LISTS package_manifests)
    get_filename_component(package_dir "${manifest}" DIRECTORY)
    get_filename_component(package "${package_dir}" NAME)
    if(EXISTS "${package_dir}/CMakeLists.txt")
        add_subdirectory("${package_dir}" "packages/${package}")
    endif()
endforeach()
