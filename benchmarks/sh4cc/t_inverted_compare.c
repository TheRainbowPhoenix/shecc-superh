int main(void)
{
    volatile int a = 4, b = 7;
    int score = 0;
    if (!(a < b)) score += 1;
    if (!(b < a)) score += 2;
    if ((a == b) == 0) score += 4;
    if ((a != b) == 0) score += 8;
    if (b >= a) score += 16;
    if (a >= b) score += 32;
    return score;
}
