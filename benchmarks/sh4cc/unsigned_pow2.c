int main(void)
{
    volatile unsigned int x = 0xf1234567u;
    unsigned int q = x / 16u;
    unsigned int r = x % 16u;
    return (q ^ r) & 255u;
}
