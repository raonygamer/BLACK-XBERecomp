# Black (original Xbox), statically recompiled

cmake_minimum_required(VERSION 3.25)
project(black LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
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

file(GLOB XBE_HOST_SOURCES CONFIGURE_DEPENDS src/*/*.cpp)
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

# DXR uses DXIL compute shaders, compiled by a build-host DXC. No runtime DXC DLL.
option(BLACK_ENABLE_DXR "Build experimental DXR effects (requires DXC)" OFF)
if(BLACK_ENABLE_DXR)
    find_program(BLACK_DXC NAMES dxc REQUIRED)
    set(DXR_HEADERS)
    foreach(entry ConvertVertices TraceEffects TraceVolume CompositeEffects ResolveVolume)
        set(header "${CMAKE_CURRENT_BINARY_DIR}/dxr/${entry}.h")
        add_custom_command(OUTPUT "${header}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/dxr"
            COMMAND "${BLACK_DXC}" -T cs_6_5 -E ${entry} -HV 2021 -O3
                -Fh "${header}" -Vn kDxr${entry}
                "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d/raytracing.hlsl"
            DEPENDS src/d3d/raytracing.hlsl VERBATIM)
        list(APPEND DXR_HEADERS "${header}")
    endforeach()
    target_sources(Black PRIVATE ${DXR_HEADERS})
    target_include_directories(Black PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/dxr")
    target_compile_definitions(Black PRIVATE BLACK_ENABLE_DXR=1)
endif()

# FSR is optional; callers supply an official SDK checkout and signed runtime DLL.
option(BLACK_ENABLE_FSR "Build the experimental FSR backend" OFF)
set(BLACK_FSR_SDK "" CACHE PATH "Official AMD FSR SDK checkout")
if(BLACK_ENABLE_FSR)
    if(NOT EXISTS "${BLACK_FSR_SDK}/Kits/FidelityFX/api/include/ffx_api.h" OR
       NOT EXISTS "${BLACK_FSR_SDK}/Kits/FidelityFX/upscalers/include/ffx_upscale.h")
        message(FATAL_ERROR "Set BLACK_FSR_SDK to an official AMD FSR SDK checkout")
    endif()
    target_include_directories(Black PRIVATE "${BLACK_FSR_SDK}/Kits/FidelityFX/api/include"
                                            "${BLACK_FSR_SDK}/Kits/FidelityFX/upscalers/include")
    target_compile_definitions(Black PRIVATE BLACK_ENABLE_FSR=1 _WINDOWS)
endif()

set_source_files_properties(src/game/subtitles.cpp PROPERTIES INCLUDE_DIRECTORIES "${tomlplusplus_SOURCE_DIR}/vendor")
configure_file(subtitles/black-subtitles-v1.json subtitles/black-subtitles-v1.json COPYONLY)
