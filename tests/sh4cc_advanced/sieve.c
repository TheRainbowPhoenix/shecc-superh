/* Count and sum primes <= 200. */
int observed[16];
int composite[201];
int main()
{
    int i;
    int j;
    int count;
    int sum;
    i = 2;
    while (i * i <= 200) {
        if (composite[i] == 0) {
            j = i * i;
            while (j <= 200) {
                composite[j] = 1;
                j = j + i;
            }
        }
        i = i + 1;
    }
    count = 0;
    sum = 0;
    i = 2;
    while (i <= 200) {
        if (composite[i] == 0) {
            count = count + 1;
            sum = sum + i;
        }
        i = i + 1;
    }
    observed[0] = count;
    observed[1] = sum;
    return (count != 46) | (sum != 4227);
}
