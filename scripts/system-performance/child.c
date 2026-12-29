/* child.c -- the process that sysbench.exe starts many times: with -DGUI it uses user32, without it only the C runtime. */
#include <windows.h>
int main(void)
{
#ifdef GUI
    return GetSystemMetrics( SM_CXSCREEN ) > 0 ? 0 : 1;
#else
    return 0;
#endif
}
