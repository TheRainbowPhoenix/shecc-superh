int f(int a, int b, int c)
{
    int x = a + b;
    int y = c - x;
    int z = (x ^ y) + y;
    return (z << 2) - x;
}
int main(void)
{
    volatile int a = 5, b = 8, c = 20;
    return f(a,b,c);
}
