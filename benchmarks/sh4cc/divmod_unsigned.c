int main(void)
{
    volatile unsigned int x = 0xf1234567u;
    unsigned int q = x / 17u;
    unsigned int r = x % 17u;
    return (q + r) & 255u;
}
