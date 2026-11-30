int main(void)
{
    volatile int n = 8;
    int total = 0;
    for (int i = 0; i < n; i++) {
        switch (i - 2) {
        case -2: total += 3; break;
        case -1: total += 5;
        case 0: total += 7; break;
        case 1: total += 11; break;
        case 3: total += 13; break;
        default: total += 17; break;
        }
    }
    return total;
}
