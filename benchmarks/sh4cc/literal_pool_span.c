int main(void)
{
    volatile unsigned int seed = 0x12345678u;
    unsigned int x = seed;
    x = (x ^ 0x81234567u) + 0x10203040u;
    x = (x ^ 0x82244668u) + 0x10213243u;
    x = (x ^ 0x83254769u) + 0x10223446u;
    x = (x ^ 0x8426486au) + 0x10233649u;
    x = (x ^ 0x8527496bu) + 0x1024384cu;
    x = (x ^ 0x86284a6cu) + 0x10253a4fu;
    x = (x ^ 0x87294b6du) + 0x10263c52u;
    x = (x ^ 0x882a4c6eu) + 0x10273e55u;
    x = (x ^ 0x892b4d6fu) + 0x10284058u;
    x = (x ^ 0x8a2c4e70u) + 0x1029425bu;
    x = (x ^ 0x8b2d4f71u) + 0x102a445eu;
    x = (x ^ 0x8c2e5072u) + 0x102b4661u;
    x = (x ^ 0x8d2f5173u) + 0x102c4864u;
    x = (x ^ 0x8e305274u) + 0x102d4a67u;
    x = (x ^ 0x8f315375u) + 0x102e4c6au;
    x = (x ^ 0x90325476u) + 0x102f4e6du;
    x = (x ^ 0x91335577u) + 0x10305070u;
    x = (x ^ 0x92345678u) + 0x10315273u;
    return x & 255u;
}
