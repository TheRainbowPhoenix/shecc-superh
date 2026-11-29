int main(void)
{
    int sum = 0;
    for (int i = 0; i < 4; i = i + 1)
        for (int j = 0; j < 3; j = j + 1)
            sum = sum + (i + 1) * (j + 2);
    return sum;
}
