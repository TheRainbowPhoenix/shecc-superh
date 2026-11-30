int probe(int a, int b, int c, int d)
{
    int x = a+b;
    int q = a/b;
    int r = a%7;
    int t = c+d;
    return x+3*q+r+t;
}
int main(void)
{
    volatile int a = 77, b = 6, c = 5, d = 9;
    return probe(a,b,c,d);
}
