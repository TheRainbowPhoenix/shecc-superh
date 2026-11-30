int main(void)
{
    volatile unsigned int x = 0xf1234567u;
    volatile unsigned int y = 3u;
    volatile int neg = -1024;
    volatile int amount = 4;
    unsigned int q = x >> amount;
    unsigned int shifted = (x & 255u) << amount;
    int right = neg >> amount;
    int cmp = y < x ? 7 : 0;
    return ((q ^ shifted) & 255u) + (right + 64) + cmp;
}
