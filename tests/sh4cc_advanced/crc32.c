/* CRC-32/ISO-HDLC known-answer vector: "123456789" -> cbf43926. */
int observed[16];
int main()
{
    int crc;
    int i;
    int j;
    int ch;
    crc = -1;
    i = 0;
    while (i < 9) {
        ch = 49 + i;
        crc = crc ^ ch;
        j = 0;
        while (j < 8) {
            if (crc & 1)
                crc = ((crc >> 1) & 2147483647) ^ -306674912;
            else
                crc = (crc >> 1) & 2147483647;
            j = j + 1;
        }
        i = i + 1;
    }
    crc = crc ^ -1;
    observed[0] = crc;
    return crc != -873187034;
}
