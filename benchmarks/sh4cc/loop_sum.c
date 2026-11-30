int main(void)
{
    volatile int limit = 16;
    int sum = 0;
    for (int i = 0; i < limit; i = i + 1)
        sum = sum + i;
    return sum;
}
