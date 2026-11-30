int tick(int n)
{
    int sum = 0;
    do {
        n -= 1;
        volatile int x = n << 1;
        sum += x;
    } while (n != 0);
    return sum;
}
int main(void)
{
    volatile int n = 5;
    return tick(n);
}
