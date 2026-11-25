/* GSH for macOS: the portable GSH shell backed by a persistent zsh session,
 * the way the Windows frontend is backed by PowerShell. */
#include "gsh_shell.h"
#include "zsh_backend.h"

int main(int argc, char **argv)
{
    static const GshBackend *const backends[] = {&gsh_zsh_backend, &gsh_native_backend};
    GshShellInfo info;
    info.product = "GSH for macOS";
    info.executable_name = "gsh";
    info.default_config = "../macos/config/shell.ini";
    info.forced_backend = NULL;
    info.backends = backends;
    info.backend_count = sizeof(backends) / sizeof(backends[0]);
    return gsh_shell_main(argc, argv, &info);
}
