/*
 * Deterministic stateful integer mixing; all 16 checkpoints checked externally.
 */
int observed[16];
int mix(int x, int n)
{
    int i;
    int shift;
    i = 0;
    while (i < n) {
        x = (x * 109 + 89) & 32767;
        shift = i & 7;
        x = (((x << shift) & 32767) ^ (x >> (shift + 1)) ^ (i * 37)) & 32767;
        i = i + 1;
    }
    return x;
}
int main()
{
    int i;
    int state;
    state = 12345;
    i = 0;
    while (i < 16) {
        state = mix(state, 64);
        observed[i] = state;
        i = i + 1;
    }
    return 0;
}
