static int muladd(int x)
{
    return x * 3 + 1;
}
int main(void)
{
    volatile int input = 7;
    return muladd(input);
}
