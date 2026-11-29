int main(void)
{
    volatile int x = -2147483647 - 1;
    int q = x / 3;
    int r = x % 3;
    return (q ^ r) & 255;
}
