int probe(int a, unsigned int b, int count)
{
    return (a >> count) + (int)(b >> count) +
           (int)(b << count) + (a >> 1) +
           (int)(b >> 2) + (int)(b << 8) + (int)(b >> 16);
}
int main(void)
{
    volatile int a = -96, c = 3;
    volatile unsigned int b = 24;
    return probe(a,b,c);
}
