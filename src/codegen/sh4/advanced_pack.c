/*
 * ELF32 big-endian Toybox EDL image writer for SON5H SH4 code and globals.
 * Header contract is the same format as the already tested sh4cc bootstrap.
 * Fixed runtime relocations remain inside SH4 code, which computes its R14 data
 * base from the program counter; its code is position independent.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define ADV_IMAGE_BASE 0x8c700000u
#define ADV_IMAGE_ARENA 0x000f0000u
#define ADV_IMAGE_LIMIT 65536u

static void adv_be16(unsigned char *out, size_t p, uint16_t x)
{
    out[p] = (unsigned char) (x >> 8);
    out[p + 1] = (unsigned char) x;
}
static void adv_be32(unsigned char *out, size_t p, uint32_t x)
{
    out[p] = (unsigned char) (x >> 24);
    out[p + 1] = (unsigned char) (x >> 16);
    out[p + 2] = (unsigned char) (x >> 8);
    out[p + 3] = (unsigned char) x;
}
static size_t adv_align4(size_t n)
{
    return (n + 3u) & ~(size_t) 3u;
}
static size_t adv_strlen(const char *x)
{
    size_t n = 0;
    while (x[n])
        n++;
    return n;
}
static int adv_streq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}
static int adv_name(const char *names, size_t length, const char *s)
{
    size_t p = 1;
    while (p < length && names[p]) {
        if (adv_streq(names + p, s))
            return (int) p;
        p += adv_strlen(names + p) + 1;
    }
    return 0;
}
static void adv_section(unsigned char *o,
                        size_t p,
                        int name,
                        int type,
                        int flags,
                        uint32_t addr,
                        uint32_t offset,
                        uint32_t size,
                        int link,
                        int info,
                        int align,
                        int entsize)
{
    adv_be32(o, p, (uint32_t) name);
    adv_be32(o, p + 4, (uint32_t) type);
    adv_be32(o, p + 8, (uint32_t) flags);
    adv_be32(o, p + 12, addr);
    adv_be32(o, p + 16, offset);
    adv_be32(o, p + 20, size);
    adv_be32(o, p + 24, (uint32_t) link);
    adv_be32(o, p + 28, (uint32_t) info);
    adv_be32(o, p + 32, (uint32_t) align);
    adv_be32(o, p + 36, (uint32_t) entsize);
}
static int adv_pack_edl(const char *command,
                        const unsigned char *instructions,
                        size_t instruction_size,
                        const unsigned char *globals,
                        size_t global_data,
                        size_t global_bss,
                        int observed_offset,
                        unsigned char *output,
                        size_t capacity,
                        size_t *written,
                        const char **error)
{
    static const char names[] =
        "\0.text\0.edl.reloc\0.edl.meta\0.edl.cmd\0.rel.text\0.symtab\0."
        "strtab\0.shstrtab\0";
    static const char strings[] = "\0_edl_entry\0observed\0";
    size_t content =
        adv_align4(instruction_size + global_data + global_bss) + 4;
    size_t text = 256;
    size_t reloc = adv_align4(text + content);
    size_t meta = adv_align4(reloc + 12);
    size_t cmd = adv_align4(meta + 2152);
    size_t rel = adv_align4(cmd + 396);
    size_t syms = adv_align4(rel + 8);
    size_t str = adv_align4(syms + 48);
    size_t shstr = adv_align4(str + sizeof(strings));
    size_t sht = adv_align4(shstr + sizeof(names));
    size_t total = sht + 9 * 40;
    size_t i, n = adv_strlen(command);
    if (!instructions || !command || !output || !written || !error ||
        !instruction_size || instruction_size > 32768 || global_data > 16384 ||
        global_bss > 32768 || content > ADV_IMAGE_ARENA || total > capacity ||
        total > ADV_IMAGE_LIMIT) {
        *error = "advanced EDL image too large";
        return -1;
    }
    if (!n || n >= 16) {
        *error = "EDL command name must be 1-15 characters";
        return -1;
    }
    for (i = 0; i < n; i++) {
        char c = command[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
              c == '-')) {
            *error = "EDL command needs lowercase ASCII letters/digits";
            return -1;
        }
    }
    memset(output, 0, total);
    memcpy(output + text, instructions, instruction_size);
    if (global_data)
        memcpy(output + text + instruction_size, globals, global_data);
    adv_be32(output, text + content - 4, ADV_IMAGE_BASE);
    adv_be32(output, reloc, 0x45445231u);
    adv_be32(output, reloc + 4, ADV_IMAGE_BASE);
    adv_be32(output, reloc + 8, ADV_IMAGE_ARENA);
    adv_be32(output, meta, 0x45444c31u);
    adv_be32(output, meta + 4, 1);
    memcpy(output + meta + 8, "sh4cc advanced C", 16);
    memcpy(output + meta + 40, "SON5H-derived advanced compiler backend", 37);
    adv_be32(output, cmd, 0x434d4431u);
    adv_be32(output, cmd + 4, 1);
    adv_be32(output, cmd + 8, 1);
    memcpy(output + cmd + 12, command, n);
    adv_be32(output, rel, ADV_IMAGE_BASE + (uint32_t) content - 4);
    adv_be32(output, rel + 4, 0x00000101u);
    /* entry point and observed[] symbols, retain symbol size for oracle */
    adv_be32(output, syms + 16, 1);
    adv_be32(output, syms + 20, ADV_IMAGE_BASE);
    adv_be32(output, syms + 24, (uint32_t) instruction_size);
    output[syms + 28] = 0x12;
    adv_be16(output, syms + 30, 1);
    if (observed_offset >= 0) {
        adv_be32(output, syms + 32, 12); /* "observed" in .strtab */
        adv_be32(output, syms + 36,
                 ADV_IMAGE_BASE + (uint32_t) instruction_size +
                     (uint32_t) observed_offset);
        adv_be32(output, syms + 40, 64);
        output[syms + 44] = 0x11;
        adv_be16(output, syms + 46, 1);
    }
    memcpy(output + str, strings, sizeof(strings));
    memcpy(output + shstr, names, sizeof(names));
    memcpy(output, "\177ELF", 4);
    output[4] = 1;
    output[5] = 2;
    output[6] = 1;
    adv_be16(output, 16, 2);
    adv_be16(output, 18, 42);
    adv_be32(output, 20, 1);
    adv_be32(output, 24, ADV_IMAGE_BASE);
    adv_be32(output, 28, 52);
    adv_be32(output, 32, (uint32_t) sht);
    adv_be32(output, 36, 0x11);
    adv_be16(output, 40, 52);
    adv_be16(output, 42, 32);
    adv_be16(output, 44, 1);
    adv_be16(output, 46, 40);
    adv_be16(output, 48, 9);
    adv_be16(output, 50, 8);
    adv_be32(output, 52, 1);
    adv_be32(output, 56, (uint32_t) text);
    adv_be32(output, 60, ADV_IMAGE_BASE);
    adv_be32(output, 64, ADV_IMAGE_BASE);
    adv_be32(output, 68, (uint32_t) content);
    adv_be32(output, 72, (uint32_t) content);
    adv_be32(output, 76, 7);
    adv_be32(output, 80, 0x100);
#define AN(s) adv_name(names, sizeof(names), s)
    adv_section(output, sht + 40, AN(".text"), 1, 7, ADV_IMAGE_BASE,
                (uint32_t) text, (uint32_t) content, 0, 0, 2, 0);
    adv_section(output, sht + 80, AN(".edl.reloc"), 1, 0, 0, (uint32_t) reloc,
                12, 0, 0, 4, 0);
    adv_section(output, sht + 120, AN(".edl.meta"), 1, 0, 0, (uint32_t) meta,
                2152, 0, 0, 4, 0);
    adv_section(output, sht + 160, AN(".edl.cmd"), 1, 0, 0, (uint32_t) cmd, 396,
                0, 0, 4, 0);
    adv_section(output, sht + 200, AN(".rel.text"), 9, 0, 0, (uint32_t) rel, 8,
                6, 1, 4, 8);
    adv_section(output, sht + 240, AN(".symtab"), 2, 0, 0, (uint32_t) syms, 48,
                7, 1, 4, 16);
    adv_section(output, sht + 280, AN(".strtab"), 3, 0, 0, (uint32_t) str,
                (uint32_t) sizeof(strings), 0, 0, 1, 0);
    adv_section(output, sht + 320, AN(".shstrtab"), 3, 0, 0, (uint32_t) shstr,
                (uint32_t) sizeof(names), 0, 0, 1, 0);
#undef AN
    *written = total;
    return 0;
}

/* Experimental standalone outputs. Entry must still be invoked with a valid
 * stack. These two forms do not import HH3 SDK/NTOS services: they are only
 * freestanding SH4BE programs; a full target runtime comes later.
 */
static void adv_le16(unsigned char *o, size_t p, uint16_t x)
{
    o[p] = (unsigned char) x;
    o[p + 1] = (unsigned char) (x >> 8);
}
static void adv_le32(unsigned char *o, size_t p, uint32_t x)
{
    o[p] = (unsigned char) x;
    o[p + 1] = (unsigned char) (x >> 8);
    o[p + 2] = (unsigned char) (x >> 16);
    o[p + 3] = (unsigned char) (x >> 24);
}
static size_t adv_align512(size_t x)
{
    return (x + 511u) & ~(size_t) 511u;
}

static int adv_pack_other(const char *target,
                          const unsigned char *instructions,
                          size_t code_bytes,
                          const unsigned char *data_bytes,
                          size_t global_data,
                          size_t global_bss,
                          unsigned char *output,
                          size_t cap,
                          size_t *written,
                          const char **error)
{
    size_t payload = adv_align4(code_bytes + global_data + global_bss);
    if (payload > cap || payload > 32768u || !code_bytes || !output ||
        !written || !error) {
        if (error)
            *error = "SH4 payload exceeds standalone output budget";
        return -1;
    }
    if (adv_streq(target, "hh3")) {
        static const char names[] = "\0.text\0.shstrtab\0";
        size_t text = 256, strings = adv_align4(text + payload);
        size_t table = adv_align4(strings + sizeof(names));
        size_t total = table + 3 * 40;
        if (total > cap) {
            *error = "HH3 ELF output too large";
            return -1;
        }
        memset(output, 0, total);
        memcpy(output + text, instructions, code_bytes);
        if (global_data)
            memcpy(output + text + code_bytes, data_bytes, global_data);
        memcpy(output + strings, names, sizeof(names));
        memcpy(output, "\177ELF", 4);
        output[4] = 1;
        output[5] = 2;
        output[6] = 1;
        adv_be16(output, 16, 2);
        adv_be16(output, 18, 42);
        adv_be32(output, 20, 1);
        adv_be32(output, 24, 0x8cff0000u);
        adv_be32(output, 28, 52);
        adv_be32(output, 32, (uint32_t) table);
        adv_be32(output, 36, 0x11);
        adv_be16(output, 40, 52);
        adv_be16(output, 42, 32);
        adv_be16(output, 44, 1);
        adv_be16(output, 46, 40);
        adv_be16(output, 48, 3);
        adv_be16(output, 50, 2);
        adv_be32(output, 52, 1);
        adv_be32(output, 56, (uint32_t) text);
        adv_be32(output, 60, 0x8cff0000u);
        adv_be32(output, 64, 0x8cff0000u);
        adv_be32(output, 68, (uint32_t) payload);
        adv_be32(output, 72, (uint32_t) payload);
        adv_be32(output, 76, 7);
        adv_be32(output, 80, 256);
        adv_section(output, table + 40, 1, 1, 7, 0x8cff0000u, (uint32_t) text,
                    (uint32_t) payload, 0, 0, 2, 0);
        adv_section(output, table + 80, 7, 3, 0, 0, (uint32_t) strings,
                    (uint32_t) sizeof(names), 0, 0, 1, 0);
        *written = total;
        return 0;
    }
    if (adv_streq(target, "ntos")) {
        size_t raw = adv_align512(payload), total = 512 + raw;
        size_t fh = 0x44, opt = 0x58, section = opt + 224;
        if (total > cap) {
            *error = "NTOS PE32 output too large";
            return -1;
        }
        memset(output, 0, total);
        output[0] = 'M';
        output[1] = 'Z';
        adv_le32(output, 0x3c, 0x40);
        memcpy(output + 0x40, "PE\0\0", 4);
        adv_le16(output, fh, 0x01a8);
        adv_le16(output, fh + 2, 1);
        adv_le16(output, fh + 16, 224);
        adv_le16(output, fh + 18, 0x0102);
        adv_le16(output, opt, 0x010b);
        output[opt + 2] = 9;
        adv_le32(output, opt + 4, (uint32_t) raw);
        adv_le32(output, opt + 16, 0x200);
        adv_le32(output, opt + 20, 0x200);
        adv_le32(output, opt + 28, 0x00400000u);
        adv_le32(output, opt + 32, 512);
        adv_le32(output, opt + 36, 512);
        adv_le16(output, opt + 40, 2);
        adv_le16(output, opt + 48, 2);
        adv_le32(output, opt + 56, (uint32_t) (0x200 + raw));
        adv_le32(output, opt + 60, 512);
        adv_le16(output, opt + 68, 9); /* Windows CE GUI */
        adv_le32(output, opt + 72, 0x10000);
        adv_le32(output, opt + 76, 0x1000);
        adv_le32(output, opt + 80, 0x10000);
        adv_le32(output, opt + 84, 0x1000);
        adv_le32(output, opt + 92, 16);
        memcpy(output + section, ".text", 5);
        adv_le32(output, section + 8, (uint32_t) payload);
        adv_le32(output, section + 12, 0x200);
        adv_le32(output, section + 16, (uint32_t) raw);
        adv_le32(output, section + 20, 512);
        adv_le32(output, section + 36,
                 0xe0000020u); /* executable, readable, writable */
        memcpy(output + 512, instructions, code_bytes);
        if (global_data)
            memcpy(output + 512 + code_bytes, data_bytes, global_data);
        *written = total;
        return 0;
    }
    *error = "unrecognized native SH4 target";
    return -1;
}
