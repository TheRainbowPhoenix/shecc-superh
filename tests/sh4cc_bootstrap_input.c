/*
 * Integer-only C source compiled ON DEVICE by sh4cc.edl. Expected return:
 * 0+2+4+1+1 = 8.
 */
int main(void)
{
    int result = 0;
    for (int i = 0; i < 5; i = i + 1) {
        if (i < 3)
            result = result + i * 2;
        else
            result = result + 1;
    }
    return result;
}
