add_executable(BlackoutTests
    Main.cpp
    MethodDecoderTest.cpp
    MixerTest.cpp
    PresentationTest.cpp
    RendererTest.cpp
    SPIRVBuilderTest.cpp
    SPIRVValidation.cpp
    NV2ADrawTest.cpp
    ShaderTranslatorTest.cpp
)
target_link_libraries(BlackoutTests PRIVATE BlackoutCore)
target_compile_features(BlackoutTests PRIVATE cxx_std_23)
set_target_properties(BlackoutTests PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON OUTPUT_NAME blackout-tests)
if(MSVC)
    target_compile_options(BlackoutTests PRIVATE /W4 /permissive-)
else()
    target_compile_options(BlackoutTests PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Generated modules are checked with the SPIR-V validator where one is installed.
find_program(BLACKOUT_SPIRV_VAL NAMES spirv-val)
if(BLACKOUT_SPIRV_VAL)
    target_compile_definitions(BlackoutTests PRIVATE BLACKOUT_SPIRV_VAL="${BLACKOUT_SPIRV_VAL}")
endif()

add_test(NAME blackout-tests COMMAND BlackoutTests)
