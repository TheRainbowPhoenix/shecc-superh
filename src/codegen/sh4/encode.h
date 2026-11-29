/*
 * sh4cc: dependency-free SH-4/SH-4A 16-bit encoder primitives. Addresses are
 * byte addresses. All branches are PC+4 relative. This is the first backend
 * unit, not yet wired into shecc's machine lowerer.
 */
#ifndef SH4CC_SH4_ENCODE_H
#define SH4CC_SH4_ENCODE_H
#include <stddef.h>
#include <stdint.h>

enum sh4cc_endian { SH4CC_BIG_ENDIAN, SH4CC_LITTLE_ENDIAN };

static inline int sh4_reg_valid(int r)
{
    return (unsigned) r < 16;
}
static inline int sh4_disp8_valid(int d)
{
    return d >= -128 && d <= 127;
}
static inline int sh4_disp12_valid(int d)
{
    return d >= -2048 && d <= 2047;
}

/* Return -1 rather than silently truncating a branch displacement. */
static inline int sh4_branch8(uint16_t *out,
                              uint16_t opcode,
                              uint32_t pc,
                              uint32_t target)
{
    int64_t delta = (int64_t) target - (int64_t) pc - 4;
    if (!out || delta % 2 || delta < -256 || delta > 254)
        return -1;
    *out = (uint16_t) (opcode | ((delta / 2) & 255));
    return 0;
}

static inline int sh4_branch12(uint16_t *out,
                               uint16_t opcode,
                               uint32_t pc,
                               uint32_t target)
{
    int64_t delta = (int64_t) target - (int64_t) pc - 4;
    if (!out || delta % 2 || delta < -4096 || delta > 4094)
        return -1;
    *out = (uint16_t) (opcode | ((delta / 2) & 4095));
    return 0;
}

static inline uint16_t sh4_mov_rr(int rm, int rn)
{
    return (uint16_t) (0x6003u | (rn << 8) | (rm << 4));
}
static inline uint16_t sh4_add_rr(int rm, int rn)
{
    return (uint16_t) (0x300cu | (rn << 8) | (rm << 4));
}
static inline uint16_t sh4_sub_rr(int rm, int rn)
{
    return (uint16_t) (0x3008u | (rn << 8) | (rm << 4));
}
static inline uint16_t sh4_cmp_eq(int rm, int rn)
{
    return (uint16_t) (0x3000u | (rn << 8) | (rm << 4));
}
static inline uint16_t sh4_mov_imm8(int rn, int imm)
{
    return (uint16_t) (0xe000u | (rn << 8) | (imm & 255));
}
static inline uint16_t sh4_add_imm8(int rn, int imm)
{
    return (uint16_t) (0x7000u | (rn << 8) | (imm & 255));
}
static inline uint16_t sh4_movl_load(int rm, int rn)
{
    return (uint16_t) (0x6002u | (rn << 8) | (rm << 4));
}
static inline uint16_t sh4_movl_store(int rm, int rn)
{
    return (uint16_t) (0x2002u | (rn << 8) | (rm << 4));
}
static inline uint16_t sh4_nop(void)
{
    return 0x0009u;
}
static inline uint16_t sh4_rts(void)
{
    return 0x000bu;
}

/* SH instructions are 16-bit even when data pointers/ELF fields are 32-bit. */
static inline void sh4_write16(uint8_t *dst,
                               uint16_t word,
                               enum sh4cc_endian endian)
{
    if (endian == SH4CC_BIG_ENDIAN) {
        dst[0] = (uint8_t) (word >> 8);
        dst[1] = (uint8_t) word;
    } else {
        dst[0] = (uint8_t) word;
        dst[1] = (uint8_t) (word >> 8);
    }
}

static inline void sh4_write32(uint8_t *dst,
                               uint32_t word,
                               enum sh4cc_endian endian)
{
    if (endian == SH4CC_BIG_ENDIAN) {
        dst[0] = (uint8_t) (word >> 24);
        dst[1] = (uint8_t) (word >> 16);
        dst[2] = (uint8_t) (word >> 8);
        dst[3] = (uint8_t) word;
    } else {
        dst[0] = (uint8_t) word;
        dst[1] = (uint8_t) (word >> 8);
        dst[2] = (uint8_t) (word >> 16);
        dst[3] = (uint8_t) (word >> 24);
    }
}
#endif
