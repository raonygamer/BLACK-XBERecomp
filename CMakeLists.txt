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

foreach(submodule Vulkan-Headers SPIRV-Headers SDL)
    if(NOT EXISTS "${PROJECT_SOURCE_DIR}/vendor/${submodule}/include")
        message(FATAL_ERROR "Missing vendor/${submodule}. Run: git submodule update --init")
    endif()
endforeach()

# SDL3, static, with the subsystems Blackout uses: the window and its events, audio, and
# game controllers.
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
foreach(subsystem GPU RENDER CAMERA SENSOR POWER DIALOG TRAY HAPTIC)
    set(SDL_${subsystem} OFF CACHE BOOL "" FORCE)
endforeach()
add_subdirectory(vendor/SDL EXCLUDE_FROM_ALL SYSTEM)

enable_testing()

# Everything but the entry point, so that the tests link the same code.
add_library(BlackoutCore STATIC
    src/apu/ADPCM.cpp
    src/apu/Mixer.cpp
    src/apu/Placement.cpp
    src/apu/Reverb.cpp
    src/apu/VoiceFilter.cpp
    src/d3d/Device.cpp
    src/d3d/VerticalBlank.cpp
    src/d3d/Direct3D.cpp
    src/d3d/PushBuffer.cpp
    src/dsound/Buffers.cpp
    src/dsound/DirectSound.cpp
    src/dsound/Streams.cpp
    src/nv2a/GPU.cpp
    src/nv2a/GPUDraw.cpp
    src/nv2a/Kelvin.cpp
    src/nv2a/MethodDecoder.cpp
    src/nv2a/PrimitiveAssembly.cpp
    src/nv2a/ShaderCache.cpp
    src/nv2a/TextureCache.cpp
    src/nv2a/TextureFormat.cpp
    src/platform/AudioOutput.cpp
    src/platform/Gamepads.cpp
    src/platform/Paths.cpp
    src/platform/Window.cpp
    src/render/Renderer.cpp
    src/render/RendererFactory.cpp
    src/render/null/NullRenderer.cpp
    src/render/vulkan/VulkanLoader.cpp
    src/render/vulkan/VulkanDraw.cpp
    src/render/vulkan/VulkanRenderer.cpp
    src/render/vulkan/VulkanResources.cpp
    src/shader/nv2a/FragmentShaderTranslator.cpp
    src/shader/nv2a/VertexShaderTranslator.cpp
    src/shader/spirv/SPIRVBuilder.cpp
    src/shader/spirv/ShaderWriter.cpp
    src/xinput/XInput.cpp
)
target_include_directories(BlackoutCore PUBLIC src)
# The Khronos headers only; the Vulkan loader is opened at run time.
target_include_directories(BlackoutCore SYSTEM PUBLIC
    vendor/Vulkan-Headers/include
    vendor/SPIRV-Headers/include
)
target_link_libraries(BlackoutCore PUBLIC bJIT::bJIT bKRNL::bKRNL SDL3::SDL3-static ${CMAKE_DL_LIBS})

if(NOT MSVC)
    # Vulkan structures are filled by name, leaving the rest zero, as they are meant to be.
    set_source_files_properties(src/render/vulkan/VulkanDraw.cpp src/render/vulkan/VulkanRenderer.cpp src/render/vulkan/VulkanResources.cpp PROPERTIES COMPILE_OPTIONS -Wno-missing-field-initializers)
endif()

add_executable(Blackout src/Main.cpp)
target_link_libraries(Blackout PRIVATE BlackoutCore)
target_compile_definitions(Blackout PRIVATE BLACKOUT_VERSION="${PROJECT_VERSION}")
set_target_properties(Blackout PROPERTIES OUTPUT_NAME blackout)

foreach(target BlackoutCore Blackout)
    target_compile_features(${target} PRIVATE cxx_std_23)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

add_test(NAME blackout-smoke COMMAND Blackout --version)
add_subdirectory(tests)

find_program(BLACKOUT_BASH NAMES bash)
if(BLACKOUT_BASH)
    add_test(NAME format COMMAND "${BLACKOUT_BASH}" tools/format.sh --check WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
    set_tests_properties(format PROPERTIES LABELS format)
endif()
