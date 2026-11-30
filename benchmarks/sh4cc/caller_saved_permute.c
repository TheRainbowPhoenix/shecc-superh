int combine(int a, int b, int c, int d)
{
    return a + 2*b + 3*c + 4*d;
}
int probe(int a, int b, int c, int d)
{
    int x = a+b, y = c+d;
    int k = combine(d,b,a,c);
    return k + 2*x + 3*y;
}
int main(void)
{
    volatile int seed = 2;
    return probe(seed,seed+1,seed+2,seed+3);
}
