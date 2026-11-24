/* GSH standalone: the portable shell with only its own native command engine.
 * Builds unchanged on macOS, Linux and Windows. */
#include "gsh_shell.h"

int main(int argc, char **argv)
{
    static const GshBackend *const backends[] = {&gsh_native_backend};
    GshShellInfo info;
    info.product = "GSH standalone";
    info.executable_name = "gsh-standalone";
#ifdef _WIN32
    info.default_config = "..\\standalone\\config\\shell.ini";
#else
    info.default_config = "../standalone/config/shell.ini";
#endif
    info.forced_backend = "native";
    info.backends = backends;
    info.backend_count = 1;
    return gsh_shell_main(argc, argv, &info);
}
