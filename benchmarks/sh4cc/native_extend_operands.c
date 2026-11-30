int probe(signed char a, unsigned char b,
          short c, unsigned short d)
{
    return a + b + c + d;
}
int main(void)
{
    volatile int a = -129, b = 257, c = -32769, d = 65537;
    return probe((signed char)a, (unsigned char)b,
                 (short)c, (unsigned short)d);
}
