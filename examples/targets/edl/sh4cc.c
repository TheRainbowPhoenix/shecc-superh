/*
 * Native EX-word Toybox shell compiler applet.
 *
 * Built with GCC SH4A-NOFPU during bootstrap; the code it emits is NOT produced
 * by shecc's VIR optimizer yet. We deliberately keep shell host access behind
 * shell_api rather than depending on newlib filesystem calls.
 */
#include "../../../src/codegen/sh4/bootstrap.c"
#include "../../../src/codegen/sh4/formats.c"
#include "shell_api.h"
#include "shell_format.h"

__attribute__((used, section(".edl.cmd"), aligned(4)))
const struct shell_manifest shell_commands = {.magic = SHELL_MANIFEST_MAGIC,
                                              .version = SHELL_MANIFEST_VERSION,
                                              .count = 1,
                                              .names = {"sh4cc"}};

EDL_METADATA const struct edl_metadata sh4cc_meta = {
    .magic = EDL_ABI_MAGIC,
    .version = EDL_ABI_VERSION,
    .title = "SH4CC bootstrap",
    .description = "Experimental small C subset compiler for SH4A"};

static char source_bytes[SH4CC_MAX_SOURCE + 1];
static unsigned char output_bytes[SH4CC_IMAGE_LIMIT];
static unsigned char intermediate[SH4CC_IMAGE_LIMIT];

static void write_message(const struct shell_api *sh, const char *message)
{
    unsigned n = 0;
    while (message[n])
        n++;
    sh->console_write(message, n);
}

static const char *filename_command(const char *path)
{
    const char *start = path;
    const char *p = path;
    static char command[16];
    unsigned n = 0;
    while (*p) {
        if (*p == '/' || *p == '\\')
            start = p + 1;
        p++;
    }
    p = start;
    while (*p && *p != '.') {
        if (n >= 15)
            return "";
        command[n++] = *p++;
    }
    command[n] = 0;
    return command;
}

static const char *file_target(const char *path)
{
    const char *p = path, *dot = NULL;

    while (*p) {
        if (*p == '.')
            dot = p;
        p++;
    }
    if (dot && sc_eq(dot, ".edl"))
        return "edl";
    if (dot && sc_eq(dot, ".hh3"))
        return "hh3";
    if (dot && (sc_eq(dot, ".exe") || sc_eq(dot, ".EXE")))
        return "ntos";
    return NULL;
}

int edl_main(const struct edl_api *api)
{
    const struct shell_api *sh = shell_from_edl(api);
    char inpath[EDL_PATH_MAX], outpath[EDL_PATH_MAX];
    int input_length;
    size_t binary_length = 0, intermediate_length = 0;
    const char *target;
    const char *error = NULL;
    if (!sh)
        return 2;
    if (sh->argc != 3) {
        write_message(sh, "usage: sh4cc SOURCE.c OUTPUT.{edl,hh3,exe}\n");
        return 2;
    }
    if (sh->resolve_path(sh->argv[1], inpath) < 0 ||
        sh->resolve_path(sh->argv[2], outpath) < 0) {
        write_message(sh, "sh4cc: invalid input/output path\n");
        return 1;
    }
    input_length = sh->file_size(inpath);
    if (input_length <= 0 || input_length > SH4CC_MAX_SOURCE) {
        write_message(sh, "sh4cc: source missing or too large (16 KiB max)\n");
        return 1;
    }
    if (sh->edl.read(inpath, 0, source_bytes, (unsigned) input_length) !=
        input_length) {
        write_message(sh, "sh4cc: unable to read C source\n");
        return 1;
    }
    target = file_target(outpath);
    if (!target) {
        write_message(sh, "sh4cc: choose .edl, .hh3 or .exe output\n");
        return 2;
    }
    if (sh4cc_compile(source_bytes, (size_t) input_length,
                      sc_eq(target, "edl") ? filename_command(outpath)
                                           : "compiled",
                      intermediate, sizeof(intermediate),
                      &intermediate_length, &error) != 0 ||
        sh4cc_transcode(intermediate, intermediate_length, target,
                        output_bytes, sizeof(output_bytes),
                        &binary_length, &error) != 0) {
        write_message(sh, "sh4cc: compile error: ");
        write_message(sh, error ? error : "unknown");
        write_message(sh, "\n");
        return 1;
    }
    if (sh->file_write(outpath, 0, output_bytes, (unsigned) binary_length,
                       SHELL_WRITE_CREATE | SHELL_WRITE_TRUNC) !=
        (int) binary_length) {
        write_message(sh, "sh4cc: failed writing output EDL\n");
        return 1;
    }
    write_message(sh, "sh4cc: SH4BE target compiled successfully\n");
    return 0;
}
