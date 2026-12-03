cmake_minimum_required(VERSION 3.25)
project(BlackoutExamples LANGUAGES CXX)

# In the shipped mod-sdk folder the examples sit in docs/examples. In a Blackout checkout the SDK is the Runtime submodule.
set(BLACKOUT_SDK "" CACHE PATH "The mod-sdk folder beside BLACK.exe, or a Blackout Runtime checkout")
if(NOT BLACKOUT_SDK)
    foreach(candidate "${CMAKE_CURRENT_SOURCE_DIR}/../.." "${CMAKE_CURRENT_SOURCE_DIR}/../../../packages/blackout-runtime")
        if(EXISTS "${candidate}/cmake/BlackoutSDK.cmake")
            get_filename_component(BLACKOUT_SDK "${candidate}" ABSOLUTE)
            break()
        endif()
    endforeach()
endif()
include("${BLACKOUT_SDK}/cmake/BlackoutSDK.cmake")

foreach(example hello-settings level-timer movie-pack texture-swap no-reload-blur guest-callback session-clock session-report)
    add_subdirectory(${example})
endforeach()
