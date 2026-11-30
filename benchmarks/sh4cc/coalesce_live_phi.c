int probe(int x, int n)
{
    int a = x, b = x + 3;
    for (int i = 0; i < n; i++) {
        if (i & 1) a += b;
        else b += a;
    }
    return a * 10 + b;
}
int main(void)
{
    volatile int seed = 2, n = 4;
    return probe(seed, n);
}
