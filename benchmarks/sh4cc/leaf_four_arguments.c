int leaf(int a, int b, int c, int d)
{
    return a + 2*b + 3*c + 4*d;
}
int main(void)
{
    volatile int seed = 3;
    int first = leaf(seed, seed+1, seed+2, seed+3);
    return first + leaf(seed+3, seed+2, seed+1, seed);
}
