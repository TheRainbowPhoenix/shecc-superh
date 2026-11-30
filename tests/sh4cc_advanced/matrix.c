/* 8x8 multiply; independently check each dot product against a formula. */
int observed[16];
int a[64];
int b[64];
int c[64];
int main()
{
    int i;
    int j;
    int k;
    int s;
    int bad;
    i = 0;
    while (i < 8) {
        j = 0;
        while (j < 8) {
            a[i * 8 + j] = i + j;
            b[i * 8 + j] = i - j;
            j = j + 1;
        }
        i = i + 1;
    }
    i = 0;
    while (i < 8) {
        j = 0;
        while (j < 8) {
            k = 0;
            s = 0;
            while (k < 8) {
                s = s + a[i * 8 + k] * b[k * 8 + j];
                k = k + 1;
            }
            c[i * 8 + j] = s;
            j = j + 1;
        }
        i = i + 1;
    }
    bad = 0;
    i = 0;
    while (i < 8) {
        j = 0;
        while (j < 8) {
            if (c[i * 8 + j] != (28 * i - 8 * i * j + 140 - 28 * j))
                bad = bad + 1;
            j = j + 1;
        }
        i = i + 1;
    }
    i = 0;
    while (i < 16) {
        observed[i] = c[i * 4];
        i = i + 1;
    }
    return bad;
}
