int f(int a, int b)
{
    int x = a - b;
    int y = x << b;
    return (a ^ y) + b + x;
}
int main(void)
{
    volatile int a = 11, b = 2;
    return f(a,b);
}
