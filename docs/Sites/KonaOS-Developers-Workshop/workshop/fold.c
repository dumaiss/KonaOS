unsigned int sum_row(const unsigned char *row) __banked
{
    unsigned int i, sum = 0;
    for (i = 0; i < 16; ++i) sum += row[i];
    return sum;
}
