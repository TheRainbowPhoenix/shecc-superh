#!/usr/bin/env python3
"""Run full *original shecc* SSA/VIR SH4 backend INSIDE SH4 EDL on RuK.

The compiler EDL itself is executed on the SuperH CPU. Each output EDL is
byte-for-byte compared with the hosted shecc --sh4-out reference, then the
resulting SH4 application is executed in a fresh RuK instance. A correct
header alone does not constitute a pass.
"""
import argparse
import hashlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile

CASES = {
    "arithmetic": ("int main(void){int a=7;int b=5;return a+b;}\n", 12),
    "branch_loop": ("""int main(void)
{
    int sum = 0;
    for (int i = 0; i < 8; i = i + 1) {
        if ((i & 1) == 0)
            sum = sum + i * 3;
        else
            sum = sum + 1;
    }
    return sum;
}
""", 40),
    "negative_div": ("""int main(void)
{
    volatile int x = -131;
    int q = x / 7;
    int r = x % 7;
    return -(q + r);
}
""", 23),
    "nested_loops": ("""int main(void)
{
    volatile int outer = 4;
    volatile int inner = 3;
    int sum = 0;
    for (int i = 0; i < outer; i = i + 1)
        for (int j = 0; j < inner; j = j + 1)
            sum = sum + (i + 1) * (j + 2);
    return sum;
}
""", 90),
    "unsigned_pow2": ("""int main(void)
{
    volatile unsigned int x = 0xf1234567u;
    unsigned int q = x / 16u;
    unsigned int r = x % 16u;
    return (q ^ r) & 255u;
}
""", 81),
    "shift_compare": ("""int main(void)
{
    volatile unsigned int x = 0xf1234567u;
    volatile unsigned int y = 3u;
    volatile int neg = -1024;
    volatile int amount = 4;
    unsigned int q = x >> amount;
    unsigned int shifted = (x & 255u) << amount;
    int right = neg >> amount;
    int cmp = y < x ? 7 : 0;
    return ((q ^ shifted) & 255u) + (right + 64) + cmp;
}
""", 45),
    "array_pointer": ("""int main(void)
{
    volatile int index = 2;
    int a[5];
    for (int i = 0; i < 5; i = i + 1)
        a[i] = i * 7 + 3;
    int *p = a;
    return p[index] + a[4];
}
""", 48),
    "byte_word_pointer": ("""int main(void)
{
    volatile int index = 1;
    unsigned char bytes[3];
    unsigned short words[3];
    bytes[0] = 1;
    bytes[1] = 250;
    bytes[2] = 3;
    words[0] = 100;
    words[1] = 40000;
    words[2] = 30;
    return ((int) bytes[index] + (int) words[index]) & 255;
}
""", 58),
    "aliased_scalar": ("""int main(void)
{
    volatile int x = 2;
    int *p = (int *) &x;
    *p = 19;
    return x + *p;
}
""", 38),    "direct_call": ("""int add3(int x) { return x + 3; }
int main(void) { volatile int y = 4; return add3(y) * 2; }
""", 14),
    "nested_call": ("""int add(int x,int y) { return x+y; }
int mul(int x,int y) { return x*y; }
int main(void) { volatile int x=4; return add(x,mul(3,7)); }
""", 25),
    "factorial_recursion": ("""int fact(int n) {
    if (n <= 1) return 1;
    return n * fact(n - 1);
}
int main(void) { volatile int n = 5; return fact(n); }
""", 120),
    "fibonacci_recursion": ("""int fib(int n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}
int main(void) { volatile int n = 7; return fib(n); }
""", 13),    "zero_global": ("""int total;
int main(void) {
    volatile int n = 7;
    total = n * 3;
    return total;
}
""", 21),
    "multiple_globals": ("""int a;
int b;
int main(void) {
    volatile int x = 7;
    a = x;
    b = x - 3;
    return a * 10 + b;
}
""", 74),
    "global_array_pointer": ("""int nums[5];
int main(void) {
    volatile int idx = 2;
    for (int i = 0; i < 5; i = i + 1)
        nums[i] = i * 5 + 1;
    int *p = nums;
    return p[idx] + nums[4];
}
""", 32),    "initialized_globals": ("""int g = 13;
int h = 7;
int main(void) {
    volatile int extra = 2;
    return g + h + extra;
}
""", 22),
    "initialized_array": ("""int nums[4] = {3,5,7,11};
int main(void) {
    volatile int i = 2;
    return nums[i] + nums[3];
}
""", 18),
    "initialized_global_pointer": ("""int counter = 3;
int *ptr = &counter;
int main(void) {
    *ptr = *ptr + 7;
    return counter;
}
""", 10),
    "ssa_live_range_stress": ("""int main(void) {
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
""", 205),
    "string_literal": ("""int main(void)
{
    const char *message = "RISC-V and SH4";
    volatile int index = 5;
    return message[index] + message[0];
}
""", 168),
    "embedded_nul_string": ("""int main(void)
{
    const unsigned char *message = "ab\\0cd";
    volatile int index = 3;
    return message[index + 1] + message[1] + message[2];
}
""", 198),
    "const_byte_table": ("""static const unsigned char table[7] =
    {3, 5, 7, 9, 11, 13, 17};
int main(void)
{
    volatile int index = 4;
    return table[index] + table[6];
}
""", 28),
    "const_word_table": ("""static const int table[6] =
    {1, 4, 9, 16, 25, 36};
int main(void)
{
    volatile int index = 4;
    return table[index] + table[2];
}
""", 34),
    "struct_fields": ("""struct Pair { unsigned char a; short b; int c; };
int main(void)
{
    struct Pair pair;
    pair.a = 241;
    pair.b = -17;
    pair.c = 29;
    struct Pair *p = &pair;
    return p->a + p->b + p->c;
}
""", 253),
    "global_struct": ("""struct Packet { int x; unsigned char y; int z; };
struct Packet packet;
int main(void)
{
    packet.x = 9;
    packet.y = 10;
    packet.z = 31;
    return packet.x + packet.y + packet.z;
}
""", 50),
    "switch_fallthrough": ("""int main(void)
{
    volatile int count = 9;
    int result = 0;
    for (int i = 0; i < count; i++) {
        switch (i & 3) {
        case 0: result += 3; break;
        case 1: result += 5;
        case 2: result += 7; break;
        default: result += 11; break;
        }
    }
    return result;
}
""", 69),
    "string_function_call": ("""int sum_ascii(const char *p)
{
    int total = 0;
    for (int i = 0; i < 3; i++) total += p[i];
    return total;
}
int main(void) { return sum_ascii("ABC"); }
""", 198),
    "struct_copy": ("""struct Record {
    int count;
    unsigned short weight;
    char code;
};
int main(void)
{
    struct Record first;
    first.count = 17;
    first.weight = 400;
    first.code = 65;
    struct Record second;
    second = first;
    return second.count + second.weight + second.code;
}
""", 482),
    "const_struct_table": ("""struct Entry { short kind; short flags; int value; };
static const struct Entry table[3] = {
    {1, 2, 12},
    {3, 4, 29},
    {5, 6, 47}
};
int main(void)
{
    volatile int i = 1;
    return table[i].kind + table[i].value;
}
""", 32),
    "global_string_pointer": ("""const char *greeting = "Hello, SH4";
int main(void)
{
    volatile int index = 7;
    return greeting[0] + greeting[index];
}
""", 155),
    "signed_pow2_negative": ("""int main(void)
{
    volatile int x = -131;
    int q = x / 8;
    int r = x % 8;
    return q + r;
}
""", -19),
    "signed_pow2_positive": ("""int main(void)
{
    volatile int x = 511;
    int q = x / 16;
    int r = x % 16;
    return q * 10 + r;
}
""", 325),
    "signed_pow2_intmin": ("""int main(void)
{
    volatile int x = (-2147483647 - 1);
    int q = x / 128;
    int r = x % 128;
    return ((q >> 24) & 255) + r;
}
""", 255),
    "signed_pow2_large_negative": ("""int main(void)
{
    volatile int x = -1234567;
    int q = x / -1024;
    int r = x % -1024;
    return (q == 1205) + 2 * (r == -647);
}
""", 3),
    "signed_pow2_intmin_divisor": ("""int main(void)
{
    volatile int x = (-2147483647 - 1);
    int q = x / (-2147483647 - 1);
    int r = x % (-2147483647 - 1);
    return (q == 1) + 2 * (r == 0);
}
""", 3),
    "unsigned_pow2_large": ("""int main(void)
{
    volatile unsigned int x = 0xf1234567u;
    unsigned int q = x / 0x80000000u;
    unsigned int r = x % 0x80000000u;
    return (q == 1u) + 2 * (r == 0x71234567u);
}
""", 3),
    "signed_const_odd_negative": ("""int main(void)
{
    volatile int x = -131;
    int q = x / -7;
    int r = x % -7;
    return (q == 18) + 2 * (r == -5);
}
""", 3),
    "signed_const_odd_positive": ("""int main(void)
{
    volatile int x = 130;
    int q = x / -7;
    int r = x % -7;
    return (q == -18) + 2 * (r == 4);
}
""", 3),
    "unsigned_const_odd_correction": ("""int main(void)
{
    volatile unsigned int x = 0xffffffffu;
    unsigned int q = x / 7u;
    unsigned int r = x % 7u;
    return (q == 613566756u) + 2 * (r == 3u);
}
""", 3),
    "unsigned_const_high_divisor": ("""int main(void)
{
    volatile unsigned int x = 0xf1234567u;
    unsigned int q = x / 0x80000001u;
    unsigned int r = x % 0x80000001u;
    return (q == 1u) + 2 * (r == 0x71234566u);
}
""", 3),
    "signed_const_intmin": ("""int main(void)
{
    volatile int x = (-2147483647 - 1);
    int q = x / 7;
    int r = x % 7;
    return (q == -306783378) + 2 * (r == -2);
}
""", 3),
    "ssa_phi_cycle": ("""int main(void)
{
    volatile int n = 5;
    int a = 1, b = 2, c = 3;
    for (int i = 0; i < n; i++) {
        int old = a;
        a = b;
        b = c;
        c = old;
    }
    return 100 * a + 10 * b + c;
}
""", 312),
    "ssa_call_pressure": ("""int bump(int x) { return x * 3 + 1; }
int main(void)
{
    volatile int seed = 7;
    int a = seed;
    int b = seed + 1;
    int c = seed + 2;
    int d = seed + 3;
    int e = seed + 4;
    int f = seed + 5;
    int g = seed + 6;
    int h = seed + 7;
    int v = bump(seed);
    return a + b + c + d + e + f + g + h + v;
}
""", 106),
    "ssa_live_through_diamond": ("""int bump(int x) { return x + 3; }
int main(void)
{
    volatile int seed = 7;
    int base = seed * 3;
    int sum = 0;
    for (int i = 0; i < 5; i++) {
        if (i & 1)
            sum += bump(base + i);
        else
            sum += base - i;
    }
    return sum + base;
}
""", 130),
    "literal_pool_reuse": ("""int main(void)
{
    volatile unsigned int a = 100;
    volatile unsigned int b = 200;
    return a / 7u + b / 7u;
}
""", 42),
    "literal_pool_span": ("""int main(void)
{
    volatile unsigned int seed = 0x12345678u;
    unsigned int x = seed;
    x = (x ^ 0x81234567u) + 0x10203040u;
    x = (x ^ 0x82244668u) + 0x10213243u;
    x = (x ^ 0x83254769u) + 0x10223446u;
    x = (x ^ 0x8426486au) + 0x10233649u;
    x = (x ^ 0x8527496bu) + 0x1024384cu;
    x = (x ^ 0x86284a6cu) + 0x10253a4fu;
    x = (x ^ 0x87294b6du) + 0x10263c52u;
    x = (x ^ 0x882a4c6eu) + 0x10273e55u;
    x = (x ^ 0x892b4d6fu) + 0x10284058u;
    x = (x ^ 0x8a2c4e70u) + 0x1029425bu;
    x = (x ^ 0x8b2d4f71u) + 0x102a445eu;
    x = (x ^ 0x8c2e5072u) + 0x102b4661u;
    x = (x ^ 0x8d2f5173u) + 0x102c4864u;
    x = (x ^ 0x8e305274u) + 0x102d4a67u;
    x = (x ^ 0x8f315375u) + 0x102e4c6au;
    x = (x ^ 0x90325476u) + 0x102f4e6du;
    x = (x ^ 0x91335577u) + 0x10305070u;
    x = (x ^ 0x92345678u) + 0x10315273u;
    return x & 255u;
}
""", 122),
    "literal_pool_cross_blocks": ("""int main(void)
{
    volatile unsigned int seed = 100;
    volatile int choose = 1;
    unsigned int x;
    if (choose)
        x = seed / 7u;
    else
        x = (seed + 1u) / 7u;
    return x + (seed + 100u) / 7u;
}
""", 42),
    "t_signed_zero": ("""int classify(int x)
{
    if (x < 0) return 11;
    if (0 < x) return 23;
    return 37;
}
int main(void)
{
    volatile int a = -9, b = 8, c = 0;
    return classify(a) + classify(b) + classify(c);
}
""", 71),
    "t_inverted_compare": ("""int main(void)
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
""", 22),
    "t_unsigned_compare": ("""int main(void)
{
    volatile unsigned int a = 0x80000000u, b = 1u;
    int score = 0;
    if (a < b) score += 1;
    if (b < a) score += 2;
    if (a >= b) score += 4;
    if (b >= a) score += 8;
    return score;
}
""", 6),
    "t_live_result": ("""int probe(int x, int y)
{
    int lt = x < y;
    volatile int saved = lt;
    int sum = x + y;
    if (lt)
        return sum + saved + lt + 10;
    return sum + saved + lt + 20;
}
int main(void)
{
    volatile int a = 4, b = 7;
    return probe(a,b) + probe(b,a);
}
""", 54),
    "t_clobber_barriers": ("""int bump(int x) { return x < 0 ? 1 : 2; }
int probe(int x, int y)
{
    int less = x < y;
    int shifted = x >> 1;
    volatile int saved = shifted;
    int other = bump(y);
    if (less)
        return saved + other + 10;
    return saved + other + 20;
}
int main(void)
{
    volatile int a = 4, b = 8;
    return probe(a,b) + probe(b,a);
}
""", 40),
    "delay_call_arguments": ("""int combine(int a, int b, int c, int d)
{
    return a + 2*b + 3*c + 4*d;
}
int main(void)
{
    volatile int seed = 3;
    return combine(seed, seed+1, seed+2, seed+3);
}
""", 50),
    "delay_branch_phi": ("""int main(void)
{
    volatile int n = 6;
    int a = 1, b = 2;
    for (int i = 0; i < n; i++) {
        int old = a;
        a = b + i;
        b = old;
    }
    return 10*a + b;
}
""", 108),
    "delay_conditional_live": ("""int probe(int x, int y)
{
    int flag = x < y;
    volatile int saved = flag;
    int next = x + y;
    if (flag) return next + saved;
    return next - saved;
}
int main(void)
{
    volatile int a = 3, b = 6;
    return probe(a,b) + probe(b,a);
}
""", 19),
    "switch_dense_table": ("""int dispatch(int x)
{
    switch (x) {
    case 3: return 19;
    case -2: return 7;
    case 0: return 13;
    case -1: return 11;
    case 4: return 23;
    case 2: return 17;
    default: return 29;
    }
}
int main(void)
{
    volatile int a = -2, b = 4, c = 1, d = -3, e = 5, f = 2;
    return dispatch(a) + dispatch(b) + dispatch(c) +
           dispatch(d) + dispatch(e) + dispatch(f);
}
""", 134),
    "switch_table_phi": ("""int main(void)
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
""", 97),
    "switch_sparse_chain": ("""int dispatch(int x)
{
    switch (x) {
    case -100: return 3;
    case 0: return 5;
    case 100: return 7;
    case 1000: return 11;
    default: return 13;
    }
}
int main(void)
{
    volatile int a = 1000, b = -100, c = 500;
    return dispatch(a) + dispatch(b) + dispatch(c);
}
""", 27),
    "coalesce_live_phi": ("""int probe(int x, int n)
{
    int a = x, b = x + 3;
    for (int i = 0; i < n; i++) {
        if (i & 1) a += b;
        else b += a;
    }
    return a * 10 + b;
}
int main(void)
{
    volatile int seed = 2, n = 4;
    return probe(seed, n);
}
""", 266),
    "coalesce_direct_loads": ("""int f(int *p, int a, int b, int c)
{
    int x = *p;
    *p = x + a;
    return x < b ? *p - c : ~x;
}
int main(void)
{
    volatile int seed = 5;
    int x = seed;
    int ret = f(&x, 7, 9, 2);
    return ret + x;
}
""", 22),
    "parallel_mixed_cycles": ("""int main(void)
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
""", 197),
    "parallel_duplicate_source": ("""int main(void)
{
    volatile int n = 4;
    int a = 1, b = 2, c = 3;
    for (int i = 0; i < n; i++) {
        int oldb = b;
        a = b;
        b = c;
        c = oldb;
    }
    return 100*a + 10*b + c;
}
""", 323),
    "native_alu_operands": ("""int combine(int a, int b, int c)
{
    int sum = a + b;
    int difference = a - b;
    int product = sum * c;
    int bits = (a & b) | (a ^ c);
    return product + difference + bits;
}
int main(void)
{
    volatile int a = 37, b = 12, c = 5;
    return combine(a,b,c);
}
""", 306),
    "native_shift_operands": ("""int probe(int a, unsigned int b, int count)
{
    return (a >> count) + (int)(b >> count) +
           (int)(b << count) + (a >> 1) +
           (int)(b >> 2) + (int)(b << 8) + (int)(b >> 16);
}
int main(void)
{
    volatile int a = -96, c = 3;
    volatile unsigned int b = 24;
    return probe(a,b,c);
}
""", 6285),
    "native_extend_operands": ("""int probe(signed char a, unsigned char b,
          short c, unsigned short d)
{
    return a + b + c + d;
}
int main(void)
{
    volatile int a = -129, b = 257, c = -32769, d = 65537;
    return probe((signed char)a, (unsigned char)b,
                 (short)c, (unsigned short)d);
}
""", 32896),
    "layout_loop_paths": ("""int main(void)
{
    volatile int n = 9;
    int total = 0;
    for (int i = 0; i < n; i++) {
        if (i == 7) break;
        if (i == 2) continue;
        if (i & 1) total += 3*i;
        else total += 2*i;
    }
    return total;
}
""", 47),
    "layout_pool_fallthrough": ("""int main(void)
{
    volatile unsigned int seed = 0x12345678u;
    volatile int n = 6;
    unsigned int x = seed;
    for (int i = 0; i < n; i++) {
        if (i & 1)
            x ^= 0x81234567u;
        else
            x ^= 0x10203040u;
        x += 0x01020304u;
    }
    return x & 255u;
}
""", 111),
    "leaf_no_frame": ("""int main(void)
{
    return 42;
}
""", 42),
    "leaf_four_arguments": ("""int leaf(int a, int b, int c, int d)
{
    return a + 2*b + 3*c + 4*d;
}
int main(void)
{
    volatile int seed = 3;
    int first = leaf(seed, seed+1, seed+2, seed+3);
    return first + leaf(seed+3, seed+2, seed+1, seed);
}
""", 90),
    "leaf_register_pressure": ("""int leaf(int a, int b, int c, int d)
{
    int e = a+b, f = b+c, g = c+d, h = d+a;
    return a+2*b+3*c+4*d+5*e+6*f+7*g+8*h;
}
int main(void)
{
    volatile int seed = 1;
    return leaf(seed, seed+1, seed+2, seed+3);
}
""", 164),
    "leaf_division_barrier": ("""int leaf(int a, int b, int c, int d)
{
    return a / b + c % 7 + d;
}
int main(void)
{
    volatile int a = 81, b = 9, c = 22, d = 13;
    return leaf(a,b,c,d);
}
""", 23),
    "last_use_alu": ("""int f(int a, int b, int c)
{
    int x = a + b;
    int y = c - x;
    int z = (x ^ y) + y;
    return (z << 2) - x;
}
int main(void)
{
    volatile int a = 5, b = 8, c = 20;
    return f(a,b,c);
}
""", 55),
    "last_use_live_inputs": ("""int f(int a, int b)
{
    int x = a - b;
    int y = x << b;
    return (a ^ y) + b + x;
}
int main(void)
{
    volatile int a = 11, b = 2;
    return f(a,b);
}
""", 58),
    "countdown_dt": ("""int count(unsigned int n)
{
    int sum = 0;
    if (n == 0) return 0;
    do {
        sum += 3;
        n -= 1;
    } while (n != 0);
    return sum;
}
int main(void)
{
    volatile unsigned int n = 9;
    return count(n) + count(0);
}
""", 27),
    "countdown_live_counter": ("""int count(int n)
{
    int sum = 0;
    do {
        sum += n;
        n -= 1;
    } while (n != 0);
    return sum + n;
}
int main(void)
{
    volatile int n = 6;
    return count(n);
}
""", 21),
    "countdown_flag_barrier": ("""int tick(int n)
{
    int sum = 0;
    do {
        n -= 1;
        volatile int x = n << 1;
        sum += x;
    } while (n != 0);
    return sum;
}
int main(void)
{
    volatile int n = 5;
    return tick(n);
}
""", 20),
    "caller_saved_permute": ("""int combine(int a, int b, int c, int d)
{
    return a + 2*b + 3*c + 4*d;
}
int probe(int a, int b, int c, int d)
{
    int x = a+b, y = c+d;
    int k = combine(d,b,a,c);
    return k + 2*x + 3*y;
}
int main(void)
{
    volatile int seed = 2;
    return probe(seed,seed+1,seed+2,seed+3);
}
""", 70),
    "caller_saved_loop": ("""int step(int x, int y)
{
    return x*3 + y;
}
int main(void)
{
    volatile int seed = 2, n = 4;
    int a = seed, b = seed+1;
    for (int i = 0; i < n; i++) {
        int t = a+i;
        b = step(b,t);
        a += i;
    }
    return a+b;
}
""", 355),
    "caller_saved_division": ("""int probe(int a, int b, int c, int d)
{
    int x = a+b;
    int q = a/b;
    int r = a%7;
    int t = c+d;
    return x+3*q+r+t;
}
int main(void)
{
    volatile int a = 77, b = 6, c = 5, d = 9;
    return probe(a,b,c,d);
}
""", 133),
    "signed_pow2_one": ("""int main(void)
{
    volatile int x = -131;
    return x / 1 + x % 1 + 131;
}
""", 0),
}


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--ruk", type=Path, required=True)
    cli.add_argument("--compiler-edl", type=Path, required=True)
    cli.add_argument("--host-sh4", type=Path, required=True)
    cli.add_argument("--report", type=Path, required=True)
    cli.add_argument("--arena-profile", choices=("compat", "extended",
                                                  "development"),
                     default="compat")
    cli.add_argument("--smoke", action="store_true")
    args = cli.parse_args()

    sys.path.insert(0, str(args.ruk.resolve()))
    from ruk.exword import EXWord
    from ruk.jcore.edl import EDLImage, run_edl
    from ruk.jcore.edl_hle import EDLServices
    from run_edl import run

    arena_size = {"compat": 0xf0000, "extended": 0x200000,
                  "development": 0x400000}[args.arena_profile]

    class CompilerMachine(EXWord):
        arena_start = 0x8c800000
        arena_end = arena_start + arena_size
        stack_start = arena_end + 0x8000
        stack_end = stack_start + 0x8000

    class Shifted(CompilerMachine):
        """Relocate without changing the compiler or overlapping its stack."""
        arena_start = (0x8c700000 if args.arena_profile == "compat"
                       else 0x8c400000)
        arena_end = arena_start + arena_size

    class Writable(EDLServices):
        def invoke(self, name):
            if name != "file_write":
                return super().invoke(name)
            addr, offset, buf, size, flags = (
                self.arg(0), self.arg(1), self.arg(2),
                self.arg(3), self.arg(4))
            if size > 65536 or flags & ~3:
                return -1
            try:
                path = self.native_path(self.cstring(addr))
                if not path.parent.is_dir():
                    return -1
                if not path.exists() and not (flags & 1):
                    return -1
                mode = ("wb" if flags & 2 else
                        "r+b" if path.exists() else "wb")
                with path.open(mode) as writer:
                    writer.seek(offset)
                    writer.write(self.read(buf, size))
                return size
            except (OSError, ValueError):
                return -1

    compiler = args.compiler_edl.resolve(strict=True)
    host = args.host_sh4.resolve(strict=True)
    compiler_image = EDLImage(compiler.read_bytes())
    assert compiler_image.end - compiler_image.base == arena_size
    if args.arena_profile != "compat":
        from ruk.jcore.edl import EDLError
        try:
            compiler_image.relocated(EXWord.arena_start, EXWord.arena_end,
                                     lambda _: 0)
        except EDLError as error:
            assert "Arena too small" in str(error)
        else:
            raise AssertionError("Extended EDL accepted by compatibility arena")

    selected = {
        name: case for name, case in CASES.items()
        if not args.smoke or name in (
            "arithmetic", "countdown_dt", "ssa_live_range_stress")
    }
    assert selected and "arithmetic" in selected
    records = []
    with tempfile.TemporaryDirectory(prefix="shecc-sh4-via-ruK-") as tmp:
        directory = Path(tmp)
        (directory / "host").mkdir()
        for name, (source, expected_rc) in selected.items():
            src = directory / (name + ".c")
            src.write_text(source)
            for mode in ("O0", "O2"):
                basename = name + "-" + mode.lower() + ".edl"
                image = directory / basename
                host_image = directory / "host" / basename
                cmd = [str(host), "--sh4-out", "--no-libc"]
                if mode == "O0":
                    cmd.append("--no-opt")
                cmd += ["-o", str(host_image), str(src)]
                subprocess.run(cmd, check=True, capture_output=True)
                commands = (("--sh4-out", "-O0", src.name, basename)
                            if mode == "O0" else
                            ("--sh4-out", src.name, basename))
                cpu = CompilerMachine()
                log = io.StringIO()
                services = Writable(cpu, directory, compiler,
                                    script="sh4cc-vir",
                                    args=commands, output=log)
                symbols = run_edl(cpu, compiler, services)
                compile_rc, compile_steps, _ = run(
                    cpu, services, symbols, max_steps=3200000)
                if compile_rc != 0 or not image.exists():
                    raise AssertionError(
                        f"{name}/{mode}: shecc resident failed "
                        f"{compile_rc}: {log.getvalue()!r}")
                actual = image.read_bytes()
                oracle = host_image.read_bytes()
                if actual != oracle:
                    raise AssertionError(
                        f"{name}/{mode}: SuperH EDL differs from host "
                        f"shecc VIR output: {len(actual)} != {len(oracle)}")
                EDLImage(actual)
                if name == "leaf_no_frame":
                    text_at = int.from_bytes(actual[56:60], "big")
                    text_len = int.from_bytes(actual[68:72], "big")
                    text = actual[text_at:text_at + text_len - 4]
                    # Return constant directly in RTS delay slot: no stack
                    # traffic, register saves, frame pointer or extra MOV.
                    assert text[:4] == bytes.fromhex("000be02a"), (
                        name, mode, text.hex())
                if name in ("switch_dense_table", "switch_sparse_chain"):
                    text_at = int.from_bytes(actual[56:60], "big")
                    text_len = int.from_bytes(actual[68:72], "big")
                    text = actual[text_at:text_at + text_len - 4]
                    # Require an actual indexed word-table load and JMP,
                    # not merely equivalent execution of a branch chain.
                    words = [int.from_bytes(text[i:i + 2], "big")
                             for i in range(0, len(text), 2)]
                    has_table = any(words[i:i + 3] == [0x002d, 0x302c, 0x402b]
                                    for i in range(len(words) - 2))
                    if name == "switch_dense_table" and mode == "O2":
                        assert has_table, (name, mode, "missing jump table")
                    if name == "switch_sparse_chain":
                        assert not has_table, (name, mode, "sparse jump table")
                if name == "literal_pool_reuse":
                    # The reciprocal 0x24924924 must be shared by both
                    # MOV.L PC-relative instructions, not two islands.
                    text_at = int.from_bytes(actual[56:60], "big")
                    text_len = int.from_bytes(actual[68:72], "big")
                    text = actual[text_at:text_at + text_len - 4]
                    targets = []
                    for off in range(0, len(text) - 1, 2):
                        word = int.from_bytes(text[off:off + 2], "big")
                        if word & 0xff00 != 0xd000:
                            continue
                        target = ((off + 4) & ~3) + 4 * (word & 255)
                        if text[target:target + 4] == bytes.fromhex("24924924"):
                            targets.append(target)
                    assert len(targets) >= 2 and len(set(targets)) == 1, (
                        name, mode, targets)
                runner = EXWord()
                run_services = EDLServices(
                    runner, directory, image, output=io.StringIO())
                run_symbols = run_edl(runner, image, run_services)
                result, steps, _ = run(
                    runner, run_services, run_symbols, max_steps=300000)
                if result != expected_rc:
                    raise AssertionError(
                        f"{name}/{mode}: SH4 result {result}, "
                        f"expected {expected_rc}, steps {steps}")
                if mode == "O2" and name in (
                        "initialized_global_pointer", "global_array_pointer",
                        "factorial_recursion", "string_literal",
                        "const_byte_table", "const_struct_table",
                        "global_string_pointer", "literal_pool_reuse",
                        "literal_pool_span", "literal_pool_cross_blocks",
                        "switch_dense_table", "switch_table_phi",
                        "layout_pool_fallthrough", "caller_saved_permute",
                        "caller_saved_loop"):
                    relocated_program = Shifted()
                    rel_services = EDLServices(
                        relocated_program, directory, image,
                        output=io.StringIO())
                    rel_symbols = run_edl(
                        relocated_program, image, rel_services)
                    relocated_result, _, _ = run(
                        relocated_program, rel_services, rel_symbols,
                        max_steps=300000)
                    if relocated_result != expected_rc:
                        raise AssertionError(
                            f"{name}/O2 generated SH4 EDL does not relocate "
                            f"correctly: {relocated_result} != {expected_rc}")
                    print(f"PASS {name}/O2 generated EDL also executes "
                          "at secondary RuK arena", flush=True)
                record = {
                    "case": name, "optimization": mode, "status": "PASS",
                    "compile_steps": compile_steps,
                    "run_steps": steps,
                    "program_return": result,
                    "image_bytes": len(actual),
                    "sha256": hashlib.sha256(actual).hexdigest(),
                    "equal_to_host": True,
                }
                records.append(record)
                print(json.dumps(record), flush=True)
                if name == "arithmetic" and mode == "O2":
                    # Relocation is a loader property: do not rebuild
                    # the compiler or patch code differently for this test.
                    # The output basename is part of Toybox's .edl.cmd
                    # manifest, so it must match the host oracle exactly.
                    # Use another directory, not a different command name.
                    moved_dir = directory / "shifted"
                    moved_dir.mkdir(exist_ok=True)
                    (moved_dir / src.name).write_text(source)
                    moved_file = moved_dir / basename
                    shifted = Shifted()
                    shifted_log = io.StringIO()
                    moved_services = Writable(
                        shifted, moved_dir, compiler, script="sh4cc-vir",
                        args=("--sh4-out", src.name, basename),
                        output=shifted_log)
                    moved_symbols = run_edl(
                        shifted, compiler, moved_services)
                    moved_rc, moved_steps, _ = run(
                        shifted, moved_services, moved_symbols,
                        max_steps=3200000)
                    if moved_rc != 0 or not moved_file.is_file() or (
                            moved_file.read_bytes() != oracle):
                        raise AssertionError(
                            "Same full shecc EDL failed to emit SH4 at "
                            f"relocated {Shifted.arena_start:#x}: status=" +
                            str(moved_rc) + ", file=" + str(moved_file.exists()) +
                            ", output=" + shifted_log.getvalue())
                    records.append({
                        "case": name, "optimization": mode,
                        "status": "PASS-RELOCATED",
                        "compiler_load_base": hex(Shifted.arena_start),
                        "compile_steps": moved_steps,
                        "equal_to_host": True
                    })
                    print("PASS same VIR/SH4 compiler at second load base",
                          flush=True)
        # Until complex arrays are supported at O2, an unsupported VIR
        # operation must return a visible nonzero status rather than spin in
        # newlib abort/_exit. If later implemented, the output must execute.
        indexed_source = directory / "indexed.c"
        indexed_source.write_text(
            "int main(void){volatile int i=1;int a[4];"
            "a[0]=3;a[1]=5;a[2]=7;a[3]=11;"
            "return a[i]+a[3];}\n")
        indexed_target = directory / "indexed-o2.edl"
        machine = CompilerMachine()
        log = io.StringIO()
        service = Writable(
            machine, directory, compiler, script="sh4cc-vir",
            args=("--sh4-out", indexed_source.name, indexed_target.name),
            output=log)
        syms = run_edl(machine, compiler, service)
        status, steps, _ = run(
            machine, service, syms, max_steps=1200000)
        if status == 0:
            if not indexed_target.exists():
                raise AssertionError("Array accepted but no ELF output")
            engine = EXWord()
            runner_service = EDLServices(
                engine, directory, indexed_target, output=io.StringIO())
            syms = run_edl(engine, indexed_target, runner_service)
            value, _, _ = run(engine, runner_service, syms, 300000)
            if value != 16:
                raise AssertionError(
                    "Array indexing generated an incorrect SH4 result")
            print("PASS optional array index target result=16")
        elif status == 134:
            if ("VIR operation not implemented for SH4"
                    not in log.getvalue()):
                raise AssertionError(
                    "Array rejected without a clear unsupported VIR diagnostic")
            if indexed_target.exists():
                raise AssertionError("Compiler emitted an incomplete EDL")
            print("PASS unsupported array O2 returns error, not a RuK hang")
        else:
            raise AssertionError(
                f"Unexpected resident SH4 compiler failure {status} "
                f"with diagnostic {log.getvalue()!r}")

    for name in ("branch_loop", "nested_loops", "arithmetic",
                 "unsigned_pow2", "shift_compare"):
        if name not in selected:
            continue
        low = next(r["run_steps"] for r in records
                   if r["case"] == name and r["optimization"] == "O0")
        high = next(r["run_steps"] for r in records
                    if r["case"] == name and r["optimization"] == "O2")
        if high >= low:
            raise AssertionError(
                f"shecc SSA O2 did not improve {name}: {low} -> {high}")
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(records, indent=2) + "\n")
    # Every selected case must run in both modes, plus the relocated
    # compiler check. The compatibility profile still selects all cases.
    assert len(records) == len(selected)*2 + 1
    assert {(r["case"], r["optimization"]) for r in records
            if r["status"] == "PASS"} == {
                (name, mode) for name in selected for mode in ("O0", "O2")
            }
    print(f"PASS {len(records)} fully resident shecc VIR-to-SH4 codegen, "
          "ELF parity and execution tests", flush=True)


if __name__ == "__main__":
    main()
