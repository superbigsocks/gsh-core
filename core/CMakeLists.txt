# gsh-config: configuration, theme and screensaver parsing (used by every frontend).
add_library(gsh-config STATIC src/core.c)
target_include_directories(gsh-config PUBLIC include)
gsh_target(gsh-config)

# gsh-shell: the portable shell (line editor, history, aliases, completion,
# native built-ins and the platform layer).
add_library(gsh-shell STATIC
    src/session.c src/complete.c src/lineedit.c src/screen.c
    src/builtins.c src/shell.c src/platform_posix.c src/platform_win.c)
target_link_libraries(gsh-shell PUBLIC gsh-config)
if(WIN32)
    target_link_libraries(gsh-shell PUBLIC user32 advapi32)
endif()
gsh_target(gsh-shell)

add_executable(gsh-tests tests/test_core.c)
target_link_libraries(gsh-tests PRIVATE gsh-config)
gsh_target(gsh-tests)
add_executable(gsh-shell-tests tests/test_shell.c)
target_link_libraries(gsh-shell-tests PRIVATE gsh-shell)
gsh_target(gsh-shell-tests)

add_test(NAME core COMMAND gsh-tests)
add_test(NAME shell COMMAND gsh-shell-tests)
