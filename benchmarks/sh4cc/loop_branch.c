int main(void)
{
    volatile int limit = 8;
    int sum = 0;
    for (int i = 0; i < limit; i = i + 1) {
        if ((i & 1) == 0)
            sum = sum + i * 3;
        else
            sum = sum + 1;
    }
    return sum;
}
