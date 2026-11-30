int dispatch(int x)
{
    switch (x) {
    case 3: return 19;
    case -2: return 7;
    case 0: return 13;
    case -1: return 11;
    case 4: return 23;
    case 2: return 17;
    default: return 29;
    }
}
int main(void)
{
    volatile int a = -2, b = 4, c = 1, d = -3, e = 5, f = 2;
    return dispatch(a) + dispatch(b) + dispatch(c) +
           dispatch(d) + dispatch(e) + dispatch(f);
}
