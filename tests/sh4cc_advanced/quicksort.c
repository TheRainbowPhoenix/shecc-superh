/* Sort a deterministic permutation; check every element and the checksum. */
int observed[16];
int a[256];
int sort(int lo, int hi)
{
    int i;
    int j;
    int p;
    int t;
    i = lo;
    j = hi;
    p = a[(lo + hi) >> 1];
    while (i <= j) {
        while (a[i] < p)
            i = i + 1;
        while (a[j] > p)
            j = j - 1;
        if (i <= j) {
            t = a[i];
            a[i] = a[j];
            a[j] = t;
            i = i + 1;
            j = j - 1;
        }
    }
    if (lo < j)
        sort(lo, j);
    if (i < hi)
        sort(i, hi);
    return 0;
}
int main()
{
    int i;
    int sum;
    int bad;
    i = 0;
    while (i < 256) {
        a[i] = (i * 73 + 19) & 255;
        i = i + 1;
    }
    sort(0, 255);
    i = 0;
    sum = 0;
    bad = 0;
    while (i < 256) {
        if (a[i] != i)
            bad = bad + 1;
        sum = sum + a[i];
        i = i + 1;
    }
    i = 0;
    while (i < 16) {
        observed[i] = a[i * 17];
        i = i + 1;
    }
    return bad | (sum != 32640);
}
