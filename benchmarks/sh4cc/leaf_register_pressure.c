int leaf(int a, int b, int c, int d)
{
    int e = a+b, f = b+c, g = c+d, h = d+a;
    return a+2*b+3*c+4*d+5*e+6*f+7*g+8*h;
}
int main(void)
{
    volatile int seed = 1;
    return leaf(seed, seed+1, seed+2, seed+3);
}
