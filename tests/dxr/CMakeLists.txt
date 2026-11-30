cmake_minimum_required(VERSION 3.25)
project(black_dxr_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(BLACK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(XBE_SDK_DIR "${BLACK_ROOT}/sdk" CACHE PATH "XboxXBE-Recomp SDK checkout")
find_program(DXC_EXECUTABLE NAMES dxc HINTS "${BLACK_ROOT}/.local/dxc/bin" NO_CMAKE_FIND_ROOT_PATH REQUIRED)
foreach(entry ConvertVertices TraceEffects TraceVolume CompositeEffects ResolveVolume)
    set(symbol kDxr${entry})
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${entry}.h"
        COMMAND "${DXC_EXECUTABLE}" -T cs_6_5 -E ${entry} -HV 2021 -O3
            -Fh "${CMAKE_CURRENT_BINARY_DIR}/${entry}.h" -Vn ${symbol}
            "${BLACK_ROOT}/../blackout-graphics/src/raytracing/RayTracing.hlsl"
        DEPENDS "${BLACK_ROOT}/../blackout-graphics/src/raytracing/RayTracing.hlsl" VERBATIM)
endforeach()
add_executable(dxr_test dxr_test.cpp "${BLACK_ROOT}/../blackout-graphics/src/raytracing/DXRRenderer.cpp"
    "${BLACK_ROOT}/../blackout-graphics/src/raytracing/DXRResources.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/ConvertVertices.h" "${CMAKE_CURRENT_BINARY_DIR}/TraceEffects.h"
    "${CMAKE_CURRENT_BINARY_DIR}/TraceVolume.h" "${CMAKE_CURRENT_BINARY_DIR}/CompositeEffects.h" "${CMAKE_CURRENT_BINARY_DIR}/ResolveVolume.h")
target_include_directories(dxr_test PRIVATE "${BLACK_ROOT}/src" "${XBE_SDK_DIR}/runtime"
    "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(dxr_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(dxr_test PRIVATE d3d12 dxgi dxguid)
