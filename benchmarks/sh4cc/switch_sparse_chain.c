int dispatch(int x)
{
    switch (x) {
    case -100: return 3;
    case 0: return 5;
    case 100: return 7;
    case 1000: return 11;
    default: return 13;
    }
}
int main(void)
{
    volatile int a = 1000, b = -100, c = 500;
    return dispatch(a) + dispatch(b) + dispatch(c);
}
