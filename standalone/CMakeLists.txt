add_executable(gsh-standalone src/main.c)
target_link_libraries(gsh-standalone PRIVATE gsh-shell)
gsh_target(gsh-standalone)

if(NOT WIN32)
    add_test(NAME standalone COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration.sh"
        "$<TARGET_FILE:gsh-standalone>")
    set_tests_properties(standalone PROPERTIES TIMEOUT 60
        ENVIRONMENT "GSH_CONFIG=${CMAKE_CURRENT_SOURCE_DIR}/config/shell.ini")
endif()
