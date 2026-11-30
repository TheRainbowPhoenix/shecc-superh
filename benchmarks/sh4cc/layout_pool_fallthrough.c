int main(void)
{
    volatile unsigned int seed = 0x12345678u;
    volatile int n = 6;
    unsigned int x = seed;
    for (int i = 0; i < n; i++) {
        if (i & 1)
            x ^= 0x81234567u;
        else
            x ^= 0x10203040u;
        x += 0x01020304u;
    }
    return x & 255u;
}
