/* Toybox command module smoke, NOT a native C compiler yet. */
#include "shell_api.h"
#include "shell_format.h"

__attribute__((used, section(".edl.cmd"), aligned(4)))
const struct shell_manifest shell_commands = {.magic = SHELL_MANIFEST_MAGIC,
                                              .version = SHELL_MANIFEST_VERSION,
                                              .count = 1,
                                              .names = {"sh4test"}};

EDL_METADATA const struct edl_metadata edl_meta = {
    .magic = EDL_ABI_MAGIC,
    .version = EDL_ABI_VERSION,
    .title = "SH4CC ABI test",
    .description = "Toybox ABI/packaging test (not a compiler)"};

int edl_main(const struct edl_api *api)
{
    const struct shell_api *sh = shell_from_edl(api);
    static const char msg[] = "SH4CC package smoke OK\n";
    if (!sh || !sh->console_write || !sh->command)
        return -1;
    return sh->console_write(msg, sizeof(msg) - 1) < 0 ? -1 : 0;
}
