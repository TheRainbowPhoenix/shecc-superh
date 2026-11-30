int main(void)
{
    volatile int x = 256;
    int q = x / 7;
    int r = x % 7;
    return q + r;
}
