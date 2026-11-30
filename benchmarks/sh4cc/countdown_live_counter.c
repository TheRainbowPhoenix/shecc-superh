int count(int n)
{
    int sum = 0;
    do {
        sum += n;
        n -= 1;
    } while (n != 0);
    return sum + n;
}
int main(void)
{
    volatile int n = 6;
    return count(n);
}
