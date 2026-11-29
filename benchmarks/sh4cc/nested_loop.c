int main(void)
{
    volatile int outer = 4;
    volatile int inner = 3;
    int sum = 0;
    for (int i = 0; i < outer; i = i + 1)
        for (int j = 0; j < inner; j = j + 1)
            sum = sum + (i + 1) * (j + 2);
    return sum;
}
