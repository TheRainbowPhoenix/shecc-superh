int main(void)
{
    volatile int x = -131;
    int q = x / 7;
    int r = x % 7;
    return -(q + r);
}
