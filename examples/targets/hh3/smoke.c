/*
 * RUK execution probe: GNU SH4A-NOFPU code, not shecc-generated yet. The fixed
 * RAM marker is outside this tiny app and RuK's symbol table. Check the result
 * while the program is running, not just the ELF header.
 */
typedef unsigned int uint32_t;
int main(void)
{
    volatile uint32_t accumulator = 7u;
    uint32_t i;
    for (i = 0; i < 8; i++)
        accumulator = (accumulator * 33u) ^ (i + 1u);
    *(volatile uint32_t *) 0x8c0f0000u = accumulator;
    return 0;
}
