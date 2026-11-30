/* RFC 1321 MD5, one-block empty and abc known-answer vectors. */
unsigned int observed[16];
unsigned int k[64];
unsigned int w[16];
unsigned int rol(unsigned int x, int s)
{
    return (x << s) | (x >> (32 - s));
}
int init0()
{
    k[0] = 0xd76aa478u;
    k[1] = 0xe8c7b756u;
    k[2] = 0x242070dbu;
    k[3] = 0xc1bdceeeu;
    k[4] = 0xf57c0fafu;
    k[5] = 0x4787c62au;
    k[6] = 0xa8304613u;
    k[7] = 0xfd469501u;
    k[8] = 0x698098d8u;
    k[9] = 0x8b44f7afu;
    k[10] = 0xffff5bb1u;
    k[11] = 0x895cd7beu;
    k[12] = 0x6b901122u;
    k[13] = 0xfd987193u;
    k[14] = 0xa679438eu;
    k[15] = 0x49b40821u;
    return 0;
}
int init1()
{
    k[16] = 0xf61e2562u;
    k[17] = 0xc040b340u;
    k[18] = 0x265e5a51u;
    k[19] = 0xe9b6c7aau;
    k[20] = 0xd62f105du;
    k[21] = 0x02441453u;
    k[22] = 0xd8a1e681u;
    k[23] = 0xe7d3fbc8u;
    k[24] = 0x21e1cde6u;
    k[25] = 0xc33707d6u;
    k[26] = 0xf4d50d87u;
    k[27] = 0x455a14edu;
    k[28] = 0xa9e3e905u;
    k[29] = 0xfcefa3f8u;
    k[30] = 0x676f02d9u;
    k[31] = 0x8d2a4c8au;
    return 0;
}
int init2()
{
    k[32] = 0xfffa3942u;
    k[33] = 0x8771f681u;
    k[34] = 0x6d9d6122u;
    k[35] = 0xfde5380cu;
    k[36] = 0xa4beea44u;
    k[37] = 0x4bdecfa9u;
    k[38] = 0xf6bb4b60u;
    k[39] = 0xbebfbc70u;
    k[40] = 0x289b7ec6u;
    k[41] = 0xeaa127fau;
    k[42] = 0xd4ef3085u;
    k[43] = 0x04881d05u;
    k[44] = 0xd9d4d039u;
    k[45] = 0xe6db99e5u;
    k[46] = 0x1fa27cf8u;
    k[47] = 0xc4ac5665u;
    return 0;
}
int init3()
{
    k[48] = 0xf4292244u;
    k[49] = 0x432aff97u;
    k[50] = 0xab9423a7u;
    k[51] = 0xfc93a039u;
    k[52] = 0x655b59c3u;
    k[53] = 0x8f0ccc92u;
    k[54] = 0xffeff47du;
    k[55] = 0x85845dd1u;
    k[56] = 0x6fa87e4fu;
    k[57] = 0xfe2ce6e0u;
    k[58] = 0xa3014314u;
    k[59] = 0x4e0811a1u;
    k[60] = 0xf7537e82u;
    k[61] = 0xbd3af235u;
    k[62] = 0x2ad7d2bbu;
    k[63] = 0xeb86d391u;
    return 0;
}
int digest(int mode)
{
    unsigned int a;
    unsigned int b;
    unsigned int c;
    unsigned int d;
    unsigned int f;
    unsigned int tmp;
    int i;
    int g;
    int s;
    i = 0;
    while (i < 16) {
        w[i] = 0;
        i = i + 1;
    }
    if (mode == 0)
        w[0] = 128;
    else {
        w[0] = 0x80636261u;
        w[14] = 24;
    }
    a = 0x67452301u;
    b = 0xefcdab89u;
    c = 0x98badcfeu;
    d = 0x10325476u;
    i = 0;
    while (i < 64) {
        if (i < 16) {
            f = (b & c) | ((~b) & d);
            g = i;
            if ((i & 3) == 0)
                s = 7;
            else if ((i & 3) == 1)
                s = 12;
            else if ((i & 3) == 2)
                s = 17;
            else
                s = 22;
        } else if (i < 32) {
            f = (d & b) | ((~d) & c);
            g = (5 * i + 1) & 15;
            if ((i & 3) == 0)
                s = 5;
            else if ((i & 3) == 1)
                s = 9;
            else if ((i & 3) == 2)
                s = 14;
            else
                s = 20;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3 * i + 5) & 15;
            if ((i & 3) == 0)
                s = 4;
            else if ((i & 3) == 1)
                s = 11;
            else if ((i & 3) == 2)
                s = 16;
            else
                s = 23;
        } else {
            f = c ^ (b | (~d));
            g = (7 * i) & 15;
            if ((i & 3) == 0)
                s = 6;
            else if ((i & 3) == 1)
                s = 10;
            else if ((i & 3) == 2)
                s = 15;
            else
                s = 21;
        }
        tmp = d;
        d = c;
        c = b;
        b = b + rol(a + f + k[i] + w[g], s);
        a = tmp;
        i = i + 1;
    }
    a = a + 0x67452301u;
    b = b + 0xefcdab89u;
    c = c + 0x98badcfeu;
    d = d + 0x10325476u;
    observed[mode * 4] = a;
    observed[mode * 4 + 1] = b;
    observed[mode * 4 + 2] = c;
    observed[mode * 4 + 3] = d;
    if (mode == 0)
        return (a != 0xd98c1dd4u) | (b != 0x04b2008fu) | (c != 0x980980e9u) |
               (d != 0x7e42f8ecu);
    return (a != 0x98500190u) | (b != 0xb04fd23cu) | (c != 0x7d3f96d6u) |
           (d != 0x727fe128u);
}
int main()
{
    init0();
    init1();
    init2();
    init3();
    return digest(0) | digest(1);
}
