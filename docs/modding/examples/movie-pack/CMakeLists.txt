# every MP4 in assets/videos goes into the package
file(GLOB movies CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/assets" "${CMAKE_CURRENT_SOURCE_DIR}/assets/videos/*.mp4")
blackout_add_package(movie-pack src/Mod.cpp ASSETS videos/README.txt ${movies})
