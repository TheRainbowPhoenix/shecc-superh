int classify(int x)
{
    if (x < 0) return 11;
    if (0 < x) return 23;
    return 37;
}
int main(void)
{
    volatile int a = -9, b = 8, c = 0;
    return classify(a) + classify(b) + classify(c);
}
