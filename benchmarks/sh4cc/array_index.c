int main(void)
{
    volatile int index = 1;
    int values[4];
    values[0] = 3;
    values[1] = 5;
    values[2] = 7;
    values[3] = 11;
    return values[index] + values[3];
}
