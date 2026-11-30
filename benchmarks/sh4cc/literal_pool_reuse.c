int main(void)
{
    volatile unsigned int a = 100;
    volatile unsigned int b = 200;
    return a / 7u + b / 7u;
}
