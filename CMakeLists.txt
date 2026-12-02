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
# src/sound, src/d3d, src/audio, src/app/GameCode.cpp and src/common/GameFiles.cpp replace the SDK ones
list(FILTER XBE_RUNTIME_SOURCES EXCLUDE REGEX "/(xdk/dsound|xdk/d3d8|gpu/texturedumper|gpu/d3d12|gpu/render_thread|audio/xaudio2|app/game_code|app/game_files|app/settings)\\.cpp$")

file(GLOB XBE_HOST_SOURCES CONFIGURE_DEPENDS src/*/*.cpp src/common/input/*.cpp src/mods/*/*.cpp)
list(FILTER XBE_HOST_SOURCES EXCLUDE REGEX "/src/game/")
# gyro aiming and the compiler window read the controllers through SDL
set_source_files_properties(src/common/Controller.cpp src/common/ControllerSensors.cpp src/app/GameCode.cpp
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
    OBJECT_DEPENDS "${BUILD_INFO};${CMAKE_CURRENT_SOURCE_DIR}/src/common/europe.patch")
target_sources(Black PRIVATE src/common/version.rc)
add_dependencies(Black build_info)
set_target_properties(Black PROPERTIES OUTPUT_NAME BLACK)


set(BLACKOUT_PACKAGES_DIR "${PROJECT_SOURCE_DIR}/packages" CACHE PATH "Directory containing Blackout packages")
set(BLACKOUT_SDK_SOURCE "${BLACKOUT_PACKAGES_DIR}/blackout-runtime" CACHE PATH "Blackout Runtime SDK source directory")
include("${BLACKOUT_SDK_SOURCE}/cmake/BlackoutSDK.cmake")
include("${BLACKOUT_SDK_SOURCE}/cmake/Semver.cmake")
target_link_libraries(Black PRIVATE semver Blackout::SDK)
target_include_directories(Black PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
set_source_files_properties(src/mods/lifecycle/RuntimeCandidates.cpp PROPERTIES INCLUDE_DIRECTORIES "${tomlplusplus_SOURCE_DIR}/vendor")

set(mod_symbols "${CMAKE_CURRENT_BINARY_DIR}/mod_symbols.inc")
add_custom_command(OUTPUT "${mod_symbols}"
    COMMAND ${CMAKE_COMMAND} "-DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/generated/game/image_symbols.h"
            "-DOUTPUT=${mod_symbols}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ModSymbols.cmake"
    DEPENDS generated/game/image_symbols.h cmake/ModSymbols.cmake VERBATIM)
target_sources(Black PRIVATE "${mod_symbols}")

configure_file(docs/native-mods.md "${mod_sdk}/README.md" COPYONLY)
install(FILES "${mod_sdk}/README.md" DESTINATION mod-sdk COMPONENT BlackoutPackages)
install(FILES README.md LICENSE DESTINATION . COMPONENT BlackoutCompiler)
install(FILES "${SDK}/LICENSE" DESTINATION licenses COMPONENT BlackoutCompiler RENAME XboxXBE-Recomp.txt)
install(FILES "${SDK}/THIRD_PARTY.txt" DESTINATION licenses COMPONENT BlackoutCompiler)
install(FILES "${zydis_SOURCE_DIR}/LICENSE" DESTINATION licenses COMPONENT BlackoutCompiler RENAME Zydis.txt)
install(FILES "${zydis_SOURCE_DIR}/dependencies/zycore/LICENSE" DESTINATION licenses COMPONENT BlackoutCompiler RENAME Zycore.txt)
install(FILES "${semver_SOURCE_DIR}/LICENSE" DESTINATION licenses COMPONENT BlackoutCompiler RENAME semver.txt)
add_custom_target(blackout-release
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/release.py"
        "${CMAKE_COMMAND}" "${CMAKE_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/BLACK-XBERecomp.zip"
    DEPENDS Black xbe_recomp
    VERBATIM)
set(BLACKOUT_OPTIONAL_PACKAGES "" CACHE STRING "Additional package IDs to build from BLACKOUT_PACKAGES_DIR")
set(package_manifests)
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
foreach(package IN LISTS bundle_selection BLACKOUT_OPTIONAL_PACKAGES)
    set(manifest "${BLACKOUT_PACKAGES_DIR}/${package}/mod.json")
    if(NOT EXISTS "${manifest}")
        message(FATAL_ERROR "Missing package manifest: ${manifest}")
    endif()
    list(APPEND package_manifests "${manifest}")
endforeach()
list(REMOVE_DUPLICATES package_manifests)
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
        add_dependencies(Black ${package})
    endif()
endforeach()
