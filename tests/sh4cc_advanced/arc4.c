/* RC4 known-answer vector: key "Key", plaintext "Plaintext". */
int observed[16];
int state[256];
int key[3];
int plain[9];
int expected[9];
int main()
{
    int i;
    int j;
    int t;
    int n;
    int a;
    int b;
    int bad;
    key[0] = 75;
    key[1] = 101;
    key[2] = 121;
    plain[0] = 80;
    plain[1] = 108;
    plain[2] = 97;
    plain[3] = 105;
    plain[4] = 110;
    plain[5] = 116;
    plain[6] = 101;
    plain[7] = 120;
    plain[8] = 116;
    expected[0] = 187;
    expected[1] = 243;
    expected[2] = 22;
    expected[3] = 232;
    expected[4] = 217;
    expected[5] = 64;
    expected[6] = 175;
    expected[7] = 10;
    expected[8] = 211;
    i = 0;
    while (i < 256) {
        state[i] = i;
        i = i + 1;
    }
    i = 0;
    j = 0;
    n = 0;
    while (i < 256) {
        j = (j + state[i] + key[n]) & 255;
        t = state[i];
        state[i] = state[j];
        state[j] = t;
        n = n + 1;
        if (n == 3)
            n = 0;
        i = i + 1;
    }
    i = 0;
    j = 0;
    n = 0;
    bad = 0;
    while (n < 9) {
        i = (i + 1) & 255;
        j = (j + state[i]) & 255;
        t = state[i];
        state[i] = state[j];
        state[j] = t;
        a = state[i];
        b = state[j];
        t = state[(a + b) & 255];
        observed[n] = plain[n] ^ t;
        if (observed[n] != expected[n])
            bad = bad + 1;
        n = n + 1;
    }
    return bad;
}
