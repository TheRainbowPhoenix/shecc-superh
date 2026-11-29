/* Signed quotient/remainder pairs: truncation toward zero. */
int observed[16];
int aa[8];
int bb[8];
int main()
{
    int i;
    aa[0] = 53;
    bb[0] = 6;
    aa[1] = -53;
    bb[1] = 6;
    aa[2] = 53;
    bb[2] = -6;
    aa[3] = -53;
    bb[3] = -6;
    aa[4] = 123456789;
    bb[4] = 12345;
    aa[5] = -123456789;
    bb[5] = 12345;
    aa[6] = 2147483647;
    bb[6] = 3;
    aa[7] = -2147483647;
    bb[7] = 7;
    i = 0;
    while (i < 8) {
        observed[i * 2] = aa[i] / bb[i];
        observed[i * 2 + 1] = aa[i] % bb[i];
        i = i + 1;
    }
    return 0;
}
