int count(unsigned int n)
{
    int sum = 0;
    if (n == 0) return 0;
    do {
        sum += 3;
        n -= 1;
    } while (n != 0);
    return sum;
}
int main(void)
{
    volatile unsigned int n = 9;
    return count(n) + count(0);
}
