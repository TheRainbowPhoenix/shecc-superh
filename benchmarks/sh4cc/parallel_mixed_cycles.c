int main(void)
{
    volatile int seed = 1, n = 5;
    int a = seed, b = seed + 1, c = seed + 2, d = seed + 3;
    int e = seed + 4, f = seed + 5, g = seed + 6, h = seed + 7;
    for (int i = 0; i < n; i++) {
        int olda = a, oldd = d, oldf = f;
        a = b; b = c; c = olda;
        d = e; e = oldd;
        f = g; g = h; h = oldf;
    }
    return a + 2*b + 3*c + 4*d + 5*e + 6*f + 7*g + 8*h;
}
