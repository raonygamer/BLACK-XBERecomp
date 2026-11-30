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
list(FILTER XBE_RUNTIME_SOURCES EXCLUDE REGEX "/(xdk/dsound|xdk/d3d8|gpu/d3d12|gpu/render_thread|audio/xaudio2|app/game_code|app/game_files)\\.cpp$")

file(GLOB XBE_HOST_SOURCES CONFIGURE_DEPENDS src/*/*.cpp src/mods/*/*.cpp)
list(FILTER XBE_HOST_SOURCES EXCLUDE REGEX "/src/d3d/(raytracing|fsr)\\.cpp$")
list(FILTER XBE_HOST_SOURCES EXCLUDE REGEX "/src/game/")
# gyro aiming and the compiler window read the controllers through SDL
set_source_files_properties(src/common/controller.cpp src/common/gyro.cpp src/app/game_code.cpp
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

option(BLACK_ENABLE_DXR "Compile DXR shaders in the graphics package" OFF)
option(BLACK_ENABLE_FSR "Compile FidelityFX in the graphics package" OFF)
set(BLACK_FSR_SDK "" CACHE PATH "Official AMD FSR SDK checkout")
# The host exposes the render interfaces even when built without any external packages.
target_compile_definitions(Black PRIVATE BLACK_ENABLE_DXR=1 BLACK_ENABLE_FSR=1)

FetchContent_Declare(safetyhook GIT_REPOSITORY https://github.com/cursey/safetyhook.git
                     GIT_TAG c3f3f306a0f12d1811c0b713ad2ed2a8ddc6cf55)
FetchContent_Declare(semver GIT_REPOSITORY https://github.com/z4kn4fein/cpp-semver.git
                     GIT_TAG 48ba35ebe3588906d623739e760de2b3529e97af)
FetchContent_Declare(miniz GIT_REPOSITORY https://github.com/richgel999/miniz.git
                     GIT_TAG d10b03cc73475af673df40f06e5cefd1d5f940d9)
FetchContent_MakeAvailable(safetyhook semver miniz)
target_link_libraries(Black PRIVATE safetyhook semver miniz comdlg32)
target_include_directories(Black PRIVATE include "${CMAKE_CURRENT_BINARY_DIR}")
set_source_files_properties(src/mods/manifest/Manifest.cpp PROPERTIES INCLUDE_DIRECTORIES "${tomlplusplus_SOURCE_DIR}/vendor")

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
configure_file(include/blackout/ModAPI.hpp "${mod_sdk}/include/blackout/ModAPI.hpp" COPYONLY)

foreach(header CaptionRenderer ControlHUD RasterShaders GPointer GAllocator GFunction Padding)
    configure_file("include/blackout/${header}.hpp" "${mod_sdk}/include/blackout/${header}.hpp" COPYONLY)
endforeach()
install(FILES "${mod_sdk}/include/blackout/RasterShaders.hpp" "${mod_sdk}/include/blackout/CaptionRenderer.hpp" "${mod_sdk}/include/blackout/ControlHUD.hpp"
    "${mod_sdk}/include/blackout/ModAPI.hpp" "${mod_sdk}/include/blackout/Context.hpp"
    "${mod_sdk}/include/blackout/GPointer.hpp" "${mod_sdk}/include/blackout/GAllocator.hpp"
    "${mod_sdk}/include/blackout/GFunction.hpp" "${mod_sdk}/include/blackout/Padding.hpp"
    DESTINATION mod-sdk/include/blackout COMPONENT BlackoutPackages)
install(FILES "${miniz_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME miniz.txt COMPONENT BlackoutPackages)
install(FILES "${mod_sdk}/licenses/SafetyHook.txt" "${mod_sdk}/licenses/cpp-semver.txt"
    DESTINATION mod-sdk/licenses COMPONENT BlackoutPackages)
install(FILES "${mod_sdk}/README.md" DESTINATION mod-sdk COMPONENT BlackoutPackages)

set(BLACKOUT_PACKAGES_DIR "${PROJECT_SOURCE_DIR}/.." CACHE PATH "Directory containing Blackout package repositories")
function(blackout_add_package name)
    set(folder "${CMAKE_BINARY_DIR}/mods/${name}")
    add_library(${name} MODULE ${ARGN})
    target_include_directories(${name} PRIVATE "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src" "${SDK}/runtime"
        "${PROJECT_SOURCE_DIR}/generated/game" "${mod_sdk}/include")
    target_compile_features(${name} PRIVATE cxx_std_23)
    set_target_properties(${name} PROPERTIES OUTPUT_NAME mod PREFIX ""
        LIBRARY_OUTPUT_DIRECTORY "${folder}" RUNTIME_OUTPUT_DIRECTORY "${folder}"
        ARCHIVE_OUTPUT_DIRECTORY "${folder}/import")
    configure_file(mod.json "${folder}/mod.json" COPYONLY)
    add_dependencies(${name} recompile_Black)
    add_dependencies(Black ${name})
    install(FILES "$<TARGET_FILE:${name}>" "${CMAKE_CURRENT_SOURCE_DIR}/mod.json"
        DESTINATION "mods/${name}" COMPONENT BlackoutPackages)
endfunction()
foreach(group symbols core ui graphics input interface gameplay development)
    set(package "blackout-${group}")
    if(EXISTS "${BLACKOUT_PACKAGES_DIR}/${package}/CMakeLists.txt")
        add_subdirectory("${BLACKOUT_PACKAGES_DIR}/${package}" "packages/${package}")
    endif()
endforeach()
