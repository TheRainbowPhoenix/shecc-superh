int main(void)
{
    int n = 17;
    int acc = 1;
    while (n > 0) {
        acc = acc + 3;
        n = n - 1;
    }
    return acc;
}
