/*
 * Native development driver for the bootstrap SH4 backend. This binary is NOT
 * upstream shecc, and is NOT the on-device EDL compiler.
 */
#include <stdio.h>
#include <string.h>
#include "../src/codegen/sh4/bootstrap.c"
#include "../src/codegen/sh4/formats.c"

static char input[SH4CC_MAX_SOURCE + 1];
static unsigned char image[SH4CC_IMAGE_LIMIT];
static unsigned char intermediate[SH4CC_IMAGE_LIMIT];

int main(int argc, char **argv)
{
    FILE *file;
    long length;
    size_t produced = 0, source_size = 0;
    const char *target = NULL;
    const char *dot;
    const char *message = NULL;
    if (argc != 3 && argc != 4) {
        fprintf(stderr, "usage: %s source.c output.{edl,hh3,exe} [command]\n",
                argv[0]);
        return 2;
    }
    dot = strrchr(argv[2], '.');
    if (dot && !strcmp(dot, ".edl"))
        target = "edl";
    else if (dot && !strcmp(dot, ".hh3"))
        target = "hh3";
    else if (dot && (!strcmp(dot, ".exe") || !strcmp(dot, ".EXE")))
        target = "ntos";
    if (!target) {
        fprintf(stderr, "output must end with .edl, .hh3 or .exe\n");
        return 2;
    }
    file = fopen(argv[1], "rb");
    if (!file) {
        perror(argv[1]);
        return 1;
    }
    if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0 ||
        length > SH4CC_MAX_SOURCE || fseek(file, 0, SEEK_SET) != 0) {
        fprintf(stderr, "input too large or unreadable\n");
        fclose(file);
        return 1;
    }
    if (fread(input, 1, (size_t) length, file) != (size_t) length) {
        fprintf(stderr, "source read failed\n");
        fclose(file);
        return 1;
    }
    fclose(file);
    if (sh4cc_compile(input, (size_t) length,
                      argc == 4 ? argv[3] : "compiled",
                      intermediate, sizeof(intermediate),
                      &source_size, &message) != 0 ||
        sh4cc_transcode(intermediate, source_size, target,
                        image, sizeof(image), &produced, &message) != 0) {
        fprintf(stderr, "sh4cc bootstrap: %s\n",
                message ? message : "unknown error");
        return 1;
    }
    file = fopen(argv[2], "wb");
    if (!file) {
        perror(argv[2]);
        return 1;
    }
    if (fwrite(image, 1, produced, file) != produced || fclose(file) != 0) {
        fprintf(stderr, "output write failed\n");
        return 1;
    }
    printf("sh4cc bootstrap: compiled %ld source bytes to %zu-byte SH4BE %s\n",
           length, produced, target);
    return 0;
}
