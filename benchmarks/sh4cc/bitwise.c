int main(void)
{
    volatile int a = 3;
    for (int i = 0; i < 10; i = i + 1)
        a = ((a * 33) ^ (i + 5)) & 255;
    return a;
}
