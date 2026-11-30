int combine(int a, int b, int c)
{
    int sum = a + b;
    int difference = a - b;
    int product = sum * c;
    int bits = (a & b) | (a ^ c);
    return product + difference + bits;
}
int main(void)
{
    volatile int a = 37, b = 12, c = 5;
    return combine(a,b,c);
}
