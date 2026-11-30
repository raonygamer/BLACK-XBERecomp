# Each package target builds its DLL and importable archive. ASSETS are relative
# to the package's assets directory and keep their paths inside the archive.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
function(blackout_add_package name)
    cmake_parse_arguments(PARSE_ARGV 1 package "" "" "ASSETS;FILES;RUNTIME_FILES")
    set(folder "${CMAKE_BINARY_DIR}/mods/${name}")
    set(module "${name}-module")
    add_library(${module} MODULE ${package_UNPARSED_ARGUMENTS})
    target_include_directories(${module} PRIVATE "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src" "${SDK}/runtime"
        "${PROJECT_SOURCE_DIR}/generated/game" "${mod_sdk}/include")
    target_compile_features(${module} PRIVATE cxx_std_23)
    set_target_properties(${module} PROPERTIES OUTPUT_NAME mod PREFIX ""
        LIBRARY_OUTPUT_DIRECTORY "${folder}/$<0:>" RUNTIME_OUTPUT_DIRECTORY "${folder}/$<0:>"
        ARCHIVE_OUTPUT_DIRECTORY "${folder}/import")
    configure_file(mod.json "${folder}/mod.json" COPYONLY)
    set(inputs "${folder}/mod.json")
    set(payload)
    foreach(file IN LISTS package_ASSETS package_FILES package_RUNTIME_FILES)
        if(file IN_LIST package_RUNTIME_FILES)
            get_filename_component(entry "${file}" NAME)
            set(source "${file}")
        elseif(file IN_LIST package_ASSETS)
            set(entry "${file}")
            set(source "assets/${file}")
        else()
            set(entry "${file}")
            set(source "${file}")
        endif()
        configure_file("${source}" "${folder}/${entry}" COPYONLY)
        list(APPEND payload "${entry}")
        list(APPEND inputs "${folder}/${entry}")
        get_filename_component(directory "${entry}" DIRECTORY)
        install(FILES "${folder}/${entry}" DESTINATION "mods/${name}/${directory}" COMPONENT BlackoutPackages)
    endforeach()
    add_dependencies(${module} recompile_Black)
    set(archive "${CMAKE_BINARY_DIR}/${name}.bmod")
    add_custom_command(OUTPUT "${archive}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/pack.py" "${archive}" mod.json mod.dll ${payload}
        DEPENDS ${module} ${inputs} "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/pack.py" "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt"
        WORKING_DIRECTORY "${folder}" VERBATIM)
    add_custom_target(${name} ALL DEPENDS "${archive}")
    set_property(TARGET ${name} PROPERTY BLACKOUT_ASSETS "${payload}")
    add_dependencies(Black ${name})
    install(FILES "$<TARGET_FILE:${module}>" "${folder}/mod.json"
        DESTINATION "mods/${name}" COMPONENT BlackoutPackages)
    install(FILES "${archive}" DESTINATION . COMPONENT BlackoutPackages)
endfunction()
