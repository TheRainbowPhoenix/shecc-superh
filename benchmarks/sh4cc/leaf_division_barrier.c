int leaf(int a, int b, int c, int d)
{
    return a / b + c % 7 + d;
}
int main(void)
{
    volatile int a = 81, b = 9, c = 22, d = 13;
    return leaf(a,b,c,d);
}
