# every image in assets/textures goes into the package
file(GLOB_RECURSE textures CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/assets"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/textures/*.dds" "${CMAKE_CURRENT_SOURCE_DIR}/assets/textures/*.png")
blackout_add_package(texture-swap src/Mod.cpp ASSETS textures/README.txt ${textures})
