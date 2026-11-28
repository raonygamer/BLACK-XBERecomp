set(patch "${CMAKE_CURRENT_LIST_DIR}/dualsense-transport.patch")
find_program(git git REQUIRED)
execute_process(COMMAND "${git}" apply --reverse --check "${patch}"
                WORKING_DIRECTORY "${SDL_SOURCE}" RESULT_VARIABLE already_applied ERROR_QUIET)
if(NOT already_applied EQUAL 0)
    execute_process(COMMAND "${git}" apply "${patch}"
                    WORKING_DIRECTORY "${SDL_SOURCE}" COMMAND_ERROR_IS_FATAL ANY)
endif()
