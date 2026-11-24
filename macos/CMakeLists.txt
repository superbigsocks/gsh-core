add_executable(gsh src/main.c src/zsh_backend.c)
target_include_directories(gsh PRIVATE src)
target_link_libraries(gsh PRIVATE gsh-shell)
gsh_target(gsh)

add_test(NAME macos COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration.sh" "$<TARGET_FILE:gsh>")
set_tests_properties(macos PROPERTIES TIMEOUT 120
    ENVIRONMENT "GSH_CONFIG=${CMAKE_CURRENT_SOURCE_DIR}/config/shell.ini")
