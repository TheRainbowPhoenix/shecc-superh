int main(void)
{
    volatile int a = 13;
    volatile int b = 7;
    return (a * 7 - b * 3) ^ 23;
}
