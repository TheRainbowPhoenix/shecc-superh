int main(void)
{
    volatile int n = 4;
    int a = 1, b = 2, c = 3;
    for (int i = 0; i < n; i++) {
        int oldb = b;
        a = b;
        b = c;
        c = oldb;
    }
    return 100*a + 10*b + c;
}
