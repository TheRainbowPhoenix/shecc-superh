int main(void)
{
    volatile int seed = 17;
    int a = seed;
    int t0 = a + 1;
    a = (t0 ^ (t0 >> 3)) + t0;
    int t1 = a + 2;
    a = (t1 ^ (t1 >> 3)) + t1;
    int t2 = a + 3;
    a = (t2 ^ (t2 >> 3)) + t2;
    int t3 = a + 4;
    a = (t3 ^ (t3 >> 3)) + t3;
    int t4 = a + 5;
    a = (t4 ^ (t4 >> 3)) + t4;
    int t5 = a + 6;
    a = (t5 ^ (t5 >> 3)) + t5;
    int t6 = a + 7;
    a = (t6 ^ (t6 >> 3)) + t6;
    int t7 = a + 8;
    a = (t7 ^ (t7 >> 3)) + t7;
    int t8 = a + 9;
    a = (t8 ^ (t8 >> 3)) + t8;
    int t9 = a + 10;
    a = (t9 ^ (t9 >> 3)) + t9;
    int t10 = a + 11;
    a = (t10 ^ (t10 >> 3)) + t10;
    int t11 = a + 12;
    a = (t11 ^ (t11 >> 3)) + t11;
    int t12 = a + 13;
    a = (t12 ^ (t12 >> 3)) + t12;
    int t13 = a + 14;
    a = (t13 ^ (t13 >> 3)) + t13;
    return a & 255;
}
