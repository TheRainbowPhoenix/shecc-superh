/* Emit a tiny pure SH4 instruction sequence using sh4cc's own encoder.
 * This binary is NOT produced from C by the shecc frontend. The probe tests
 * register fields, PC-relative branch encoding, BE16 serialization and RTS.
 */
#include "../src/codegen/sh4/encode.h"
#include <stdio.h>

int main(int argc, char **argv)
{
    uint16_t op[] = {
        /* 0 */ sh4_mov_imm8(0, 5),
        /* 1 */ sh4_mov_imm8(1, 7),
        /* 2 */ sh4_add_rr(1, 0),      /* r0 = 12 */
        /* 3 */ sh4_mov_imm8(2, 12),
        /* 4 */ sh4_cmp_eq(2, 0),      /* T = 1 */
        /* 5 */ 0,                     /* bt success */
        /* 6 */ sh4_mov_imm8(0, 99),   /* must NOT run */
        /* 7 */ sh4_nop(),
        /* 8 */ sh4_sub_rr(1, 0),      /* r0 = 5 */
        /* 9 */ sh4_rts(),
        /* 10 */ sh4_nop(),            /* RTS delay slot */
    };
    uint8_t bytes[sizeof(op)];
    FILE *file;
    size_t i;
    uint16_t branch = 0;
    if (argc != 2 || sh4_branch8(&branch, 0x8900u,
                                  0x8c80000au, 0x8c800010u) != 0)
        return 2;
    op[5] = branch;
    for (i = 0; i < sizeof(op) / sizeof(op[0]); i++)
        sh4_write16(bytes + i * 2, op[i], SH4CC_BIG_ENDIAN);
    file = fopen(argv[1], "wb");
    if (!file)
        return 3;
    if (fwrite(bytes, 1, sizeof(bytes), file) != sizeof(bytes)) {
        fclose(file);
        return 4;
    }
    return fclose(file) != 0;
}
