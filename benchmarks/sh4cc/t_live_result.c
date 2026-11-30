int probe(int x, int y)
{
    int lt = x < y;
    volatile int saved = lt;
    int sum = x + y;
    if (lt)
        return sum + saved + lt + 10;
    return sum + saved + lt + 20;
}
int main(void)
{
    volatile int a = 4, b = 7;
    return probe(a,b) + probe(b,a);
}
