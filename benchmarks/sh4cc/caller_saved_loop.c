int step(int x, int y)
{
    return x*3 + y;
}
int main(void)
{
    volatile int seed = 2, n = 4;
    int a = seed, b = seed+1;
    for (int i = 0; i < n; i++) {
        int t = a+i;
        b = step(b,t);
        a += i;
    }
    return a+b;
}
