/* Standalone EX-word resident D01 smoke; this is NOT sh4cc yet. */
#include <gint/display.h>
int main(void)
{
    dclear(C_WHITE);
    dtext(8, 8, C_BLACK, "SH4CC D01 packaging test");
    dupdate();
    return 0;
}
