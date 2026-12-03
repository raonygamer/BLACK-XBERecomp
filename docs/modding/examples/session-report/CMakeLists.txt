blackout_add_package(session-report src/Mod.cpp)
# the provider's public header
target_include_directories(session-report-module PRIVATE ../session-clock/include)
