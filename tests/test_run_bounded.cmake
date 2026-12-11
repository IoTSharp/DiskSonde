function(check_exit expected)
    execute_process(COMMAND "${DS_CLI}" --run-bounded ${ARGN}
        TIMEOUT 5 RESULT_VARIABLE exit_code)
    if(NOT "${exit_code}" STREQUAL "${expected}")
        message(FATAL_ERROR "Bounded command returned ${exit_code}, expected ${expected}")
    endif()
endfunction()

check_exit(0 1 1 -- /bin/true)
check_exit(7 1 1 -- /bin/sh -c "exit 7")
check_exit(125 0 1 -- /bin/true)
check_exit(124 1 1 -- /bin/sleep 10)

execute_process(COMMAND "${DS_CLI}" --run-bounded 1 1 --
    /bin/sh -c "trap '' TERM; /bin/sleep 10 & wait"
    TIMEOUT 5 RESULT_VARIABLE exit_code)
if(NOT "${exit_code}" STREQUAL "124")
    message(FATAL_ERROR "The child group ignored SIGTERM, expected SIGKILL and exit 124, got ${exit_code}")
endif()

file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/rename-target")
execute_process(COMMAND "${CMAKE_COMMAND}" -E create_symlink
    "${CMAKE_CURRENT_BINARY_DIR}/rename-target" "${CMAKE_CURRENT_BINARY_DIR}/rename-current"
    TIMEOUT 3 RESULT_VARIABLE exit_code)
if(NOT "${exit_code}" STREQUAL "0")
    message(FATAL_ERROR "Cannot prepare rename destination")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rename-next" "replacement")
execute_process(COMMAND "${DS_CLI}" --lane-rename
    "${CMAKE_CURRENT_BINARY_DIR}/rename-next" "${CMAKE_CURRENT_BINARY_DIR}/rename-current"
    TIMEOUT 3 RESULT_VARIABLE exit_code)
if(NOT "${exit_code}" STREQUAL "0" OR IS_SYMLINK "${CMAKE_CURRENT_BINARY_DIR}/rename-current")
    message(FATAL_ERROR "The rename must replace the destination symlink itself")
endif()
file(REMOVE "${CMAKE_CURRENT_BINARY_DIR}/rename-current")
