int main(void)
{
    volatile int x = -17;
    int sum = 0;
    for (int i = 0; i < 6; i = i + 1) {
        if (x + i < -13)
            sum = sum + 2;
        else
            sum = sum + 3;
    }
    return sum;
}
