int main(void)
{
    volatile int index = 1;
    int values[4] = {3, 5, 7, 11};
    return values[index] + values[3];
}
