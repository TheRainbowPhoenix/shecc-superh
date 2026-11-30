/* SHA-256 one-block abc vector; output checked by host hashlib. */
unsigned int observed[16];
unsigned int k[64];
unsigned int w[64];
unsigned int ror(unsigned int x, int s)
{
    return (x >> s) | (x << (32 - s));
}
int init0()
{
    k[0] = 0x428a2f98u;
    k[1] = 0x71374491u;
    k[2] = 0xb5c0fbcfu;
    k[3] = 0xe9b5dba5u;
    k[4] = 0x3956c25bu;
    k[5] = 0x59f111f1u;
    k[6] = 0x923f82a4u;
    k[7] = 0xab1c5ed5u;
    k[8] = 0xd807aa98u;
    k[9] = 0x12835b01u;
    k[10] = 0x243185beu;
    k[11] = 0x550c7dc3u;
    k[12] = 0x72be5d74u;
    k[13] = 0x80deb1feu;
    k[14] = 0x9bdc06a7u;
    k[15] = 0xc19bf174u;
    return 0;
}
int init1()
{
    k[16] = 0xe49b69c1u;
    k[17] = 0xefbe4786u;
    k[18] = 0x0fc19dc6u;
    k[19] = 0x240ca1ccu;
    k[20] = 0x2de92c6fu;
    k[21] = 0x4a7484aau;
    k[22] = 0x5cb0a9dcu;
    k[23] = 0x76f988dau;
    k[24] = 0x983e5152u;
    k[25] = 0xa831c66du;
    k[26] = 0xb00327c8u;
    k[27] = 0xbf597fc7u;
    k[28] = 0xc6e00bf3u;
    k[29] = 0xd5a79147u;
    k[30] = 0x06ca6351u;
    k[31] = 0x14292967u;
    return 0;
}
int init2()
{
    k[32] = 0x27b70a85u;
    k[33] = 0x2e1b2138u;
    k[34] = 0x4d2c6dfcu;
    k[35] = 0x53380d13u;
    k[36] = 0x650a7354u;
    k[37] = 0x766a0abbu;
    k[38] = 0x81c2c92eu;
    k[39] = 0x92722c85u;
    k[40] = 0xa2bfe8a1u;
    k[41] = 0xa81a664bu;
    k[42] = 0xc24b8b70u;
    k[43] = 0xc76c51a3u;
    k[44] = 0xd192e819u;
    k[45] = 0xd6990624u;
    k[46] = 0xf40e3585u;
    k[47] = 0x106aa070u;
    return 0;
}
int init3()
{
    k[48] = 0x19a4c116u;
    k[49] = 0x1e376c08u;
    k[50] = 0x2748774cu;
    k[51] = 0x34b0bcb5u;
    k[52] = 0x391c0cb3u;
    k[53] = 0x4ed8aa4au;
    k[54] = 0x5b9cca4fu;
    k[55] = 0x682e6ff3u;
    k[56] = 0x748f82eeu;
    k[57] = 0x78a5636fu;
    k[58] = 0x84c87814u;
    k[59] = 0x8cc70208u;
    k[60] = 0x90befffau;
    k[61] = 0xa4506cebu;
    k[62] = 0xbef9a3f7u;
    k[63] = 0xc67178f2u;
    return 0;
}
int main()
{
    unsigned int a;
    unsigned int b;
    unsigned int c;
    unsigned int d;
    unsigned int e;
    unsigned int f;
    unsigned int g;
    unsigned int h;
    unsigned int s0;
    unsigned int s1;
    unsigned int t1;
    unsigned int t2;
    unsigned int ch;
    unsigned int maj;
    int i;
    init0();
    init1();
    init2();
    init3();
    i = 0;
    while (i < 64) {
        w[i] = 0;
        i = i + 1;
    }
    w[0] = 0x61626380u;
    w[15] = 24;
    i = 16;
    while (i < 64) {
        s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        i = i + 1;
    }
    a = 0x6a09e667u;
    b = 0xbb67ae85u;
    c = 0x3c6ef372u;
    d = 0xa54ff53au;
    e = 0x510e527fu;
    f = 0x9b05688cu;
    g = 0x1f83d9abu;
    h = 0x5be0cd19u;
    i = 0;
    while (i < 64) {
        s1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
        ch = (e & f) ^ ((~e) & g);
        t1 = h + s1 + ch + k[i] + w[i];
        s0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
        maj = (a & b) ^ (a & c) ^ (b & c);
        t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
        i = i + 1;
    }
    observed[0] = a + 0x6a09e667u;
    observed[1] = b + 0xbb67ae85u;
    observed[2] = c + 0x3c6ef372u;
    observed[3] = d + 0xa54ff53au;
    observed[4] = e + 0x510e527fu;
    observed[5] = f + 0x9b05688cu;
    observed[6] = g + 0x1f83d9abu;
    observed[7] = h + 0x5be0cd19u;
    return 0;
}
