/*
 * Experimental advanced on-device sh4cc: GCC-built SH4 Toybox EDL. C parser,
 * local-register allocator and code generator execute ON DEVICE. Based on
 * user's SON5H source, with compact tables + EDL output format.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "shell_api.h"
#include "shell_format.h"
#define SH4CC_ADVANCED 1

static const struct shell_api *sh4cc_service;
static void *sh4cc_jump[5];
static char sh4cc_error_text[256];
static unsigned sh4cc_error_len;
void sh4cc_advanced_fail(void)
{
    __builtin_longjmp(sh4cc_jump, 1);
}
void sh4cc_advanced_log(const char *s)
{
    unsigned n = 0;
    while (s[n])
        n++;
    if (sh4cc_service && sh4cc_service->console_write)
        sh4cc_service->console_write(s, n);
    while (*s && sh4cc_error_len < sizeof(sh4cc_error_text) - 1)
        sh4cc_error_text[sh4cc_error_len++] = *s++;
    sh4cc_error_text[sh4cc_error_len] = 0;
}
#include "../../../src/codegen/sh4/advanced_pack.c"
#include "../../../src/codegen/sh4/son5h_core.c"

__attribute__((used, section(".edl.cmd"), aligned(4)))
const struct shell_manifest shell_commands = {.magic = SHELL_MANIFEST_MAGIC,
                                              .version = SHELL_MANIFEST_VERSION,
                                              .count = 1,
                                              .names = {"sh4cc"}};
EDL_METADATA const struct edl_metadata sh4cc_metadata = {
    .magic = EDL_ABI_MAGIC,
    .version = EDL_ABI_VERSION,
    .title = "sh4cc optimizing C",
    .description = "Compact advanced SH4AL-DSP integer C compiler"};
static unsigned char sh4cc_output[ADV_IMAGE_LIMIT];
static char sh4cc_input_path[EDL_PATH_MAX], sh4cc_output_path[EDL_PATH_MAX];
static char sh4cc_command[16];
static void sh4cc_print(const char *s)
{
    if (sh4cc_service && sh4cc_service->console_write) {
        size_t n = 0;
        while (s[n])
            n++;
        sh4cc_service->console_write(s, (unsigned) n);
    }
}
static int sh4cc_basename(const char *path)
{
    const char *base = path, *p = path;
    int k = 0;
    while (*p) {
        if (*p == '/' || *p == '\\')
            base = p + 1;
        p++;
    }
    while (base[k] && base[k] != '.') {
        if (k == 15)
            return -1;
        sh4cc_command[k] = base[k];
        k++;
    }
    sh4cc_command[k] = 0;
    return k > 0 ? 0 : -1;
}
int edl_main(const struct edl_api *api)
{
    const struct shell_api *sh = shell_from_edl(api);
    const char *in, *out, *target = "edl";
    const char *message = 0;
    size_t output_size = 0;
    int len, bss_end, observed = -1, i = 1;
    if (!sh || !sh->file_size || !sh->file_write || !sh->resolve_path ||
        !sh->edl.read)
        return 2;
    sh4cc_service = sh;
    if (sh->argc >= 2 && adv_streq(sh->argv[1], "--help")) {
        sh4cc_print("sh4cc [-O0|-O1|-O2] source.c result.{edl,hh3,exe}\n");
        return 0;
    }
    sh4cc_optimization_level = 2;
    if (sh->argc > 1 &&
        (adv_streq(sh->argv[1], "-O0") || adv_streq(sh->argv[1], "-O1") ||
         adv_streq(sh->argv[1], "-O2"))) {
        sh4cc_optimization_level = sh->argv[1][2] - '0';
        i++;
    }
    if (sh->argc != i + 2) {
        sh4cc_print(
            "usage: sh4cc [-O0|-O1|-O2] source.c program.{edl,hh3,exe}\n");
        return 2;
    }
    in = sh->argv[i];
    out = sh->argv[i + 1];
    {
        const char *ext = out;
        const char *p = out;
        while (*p) {
            if (*p == '.')
                ext = p;
            p++;
        }
        if (adv_streq(ext, ".hh3"))
            target = "hh3";
        else if (adv_streq(ext, ".exe") || adv_streq(ext, ".EXE"))
            target = "ntos";
        else if (!adv_streq(ext, ".edl")) {
            sh4cc_print("sh4cc: output must be .edl, .hh3 or .exe\n");
            return 2;
        }
    }
    if (sh->resolve_path(in, sh4cc_input_path) < 0 ||
        sh->resolve_path(out, sh4cc_output_path) < 0 ||
        sh4cc_basename(sh4cc_output_path) < 0) {
        sh4cc_print("sh4cc: invalid path or EDL command name\n");
        return 2;
    }
    len = sh->file_size(sh4cc_input_path);
    if (len <= 0 || len >= SRCMAX) {
        sh4cc_print("sh4cc: input missing or exceeds source budget\n");
        return 1;
    }
    if (sh->edl.read(sh4cc_input_path, 0, src, (unsigned) len) != len) {
        sh4cc_print("sh4cc: source read error\n");
        return 1;
    }
    src[len] = 0;
    p = src;
    sh4cc_error_len = 0;
    /* setjmp/longjmp lets parser errors return safely to the Toybox shell. */
    if (__builtin_setjmp(sh4cc_jump))
        return 1;
    setup();
    compile();
    bss_end = ndata;
    for (struct Sym *sym = globals; sym; sym = sym->next) {
        if (sym->kind == SGLOBAL && sym->off + sym->ty->size > bss_end)
            bss_end = sym->off + sym->ty->size;
        if (sym->kind == SGLOBAL && seq(sym->name, "observed"))
            observed = sym->off;
    }
    if ((adv_streq(target, "edl")
             ? adv_pack_edl(sh4cc_command, code, (size_t) pc,
                            (const unsigned char *) data, (size_t) ndata,
                            (size_t) (bss_end - ndata), observed, sh4cc_output,
                            sizeof(sh4cc_output), &output_size, &message)
             : adv_pack_other(target, code, (size_t) pc,
                              (const unsigned char *) data, (size_t) ndata,
                              (size_t) (bss_end - ndata), sh4cc_output,
                              sizeof(sh4cc_output), &output_size, &message))) {
        sh4cc_print("sh4cc: output format error: ");
        sh4cc_print(message ? message : "invalid image");
        sh4cc_print("\n");
        return 1;
    }
    if (sh->file_write(
            sh4cc_output_path, 0, sh4cc_output, (unsigned) output_size,
            SHELL_WRITE_CREATE | SHELL_WRITE_TRUNC) != (int) output_size) {
        sh4cc_print("sh4cc: unable to write EDL\n");
        return 1;
    }
    sh4cc_print("sh4cc: SH4BE optimizing target compiled successfully\n");
    return 0;
}
