#include <assert.h>
#include <string.h>
#include "../src/codegen/sh4/encode.h"

int main(void)
{
    uint16_t instruction = 0;
    uint8_t bytes[4];

    assert(sh4_reg_valid(0) && sh4_reg_valid(15));
    assert(!sh4_reg_valid(-1) && !sh4_reg_valid(16));
    assert(sh4_mov_rr(4, 0) == 0x6043);
    assert(sh4_mov_imm8(4, -1) == 0xe4ff);
    assert(sh4_add_rr(5, 4) == 0x345c);
    assert(sh4_sub_rr(2, 3) == 0x3328);
    assert(sh4_cmp_eq(5, 4) == 0x3450);
    assert(sh4_add_imm8(0, 1) == 0x7001);
    assert(sh4_movl_load(4, 0) == 0x6042);
    assert(sh4_movl_store(0, 4) == 0x2402);
    assert(sh4_rts() == 0x000b);
    assert(sh4_nop() == 0x0009);
    assert(sh4_branch12(&instruction, 0xa000, 0x1000, 0x1008) == 0);
    assert(instruction == 0xa002);
    assert(sh4_branch8(&instruction, 0x8900, 0x1000, 0x0ffc) == 0);
    assert(instruction == 0x89fc);
    assert(sh4_branch8(&instruction, 0x8b00, 0x1000, 0x2000) == -1);
    assert(sh4_branch12(&instruction, 0xa000, 0x1000, 0x1001) == -1);
    sh4_write16(bytes, 0xe4ff, SH4CC_BIG_ENDIAN);
    assert(memcmp(bytes, "\xe4\xff", 2) == 0);
    sh4_write16(bytes, 0xe4ff, SH4CC_LITTLE_ENDIAN);
    assert(memcmp(bytes, "\xff\xe4", 2) == 0);
    sh4_write32(bytes, 0x12345678, SH4CC_BIG_ENDIAN);
    assert(memcmp(bytes, "\x12\x34\x56\x78", 4) == 0);
    sh4_write32(bytes, 0x12345678, SH4CC_LITTLE_ENDIAN);
    assert(memcmp(bytes, "\x78\x56\x34\x12", 4) == 0);
    return 0;
}
