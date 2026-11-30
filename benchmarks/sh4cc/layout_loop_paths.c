int main(void)
{
    volatile int n = 9;
    int total = 0;
    for (int i = 0; i < n; i++) {
        if (i == 7) break;
        if (i == 2) continue;
        if (i & 1) total += 3*i;
        else total += 2*i;
    }
    return total;
}
