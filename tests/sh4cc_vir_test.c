/*
 * A nontrivial SSA test: signed arithmetic, control flow, loop-carried phi
 * arguments and memory effects. Expected: 40.
 */
int main(void)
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
