/* Intel's RCPSS / RSQRTSS, bit for bit. */
#include "rcp_tab.h"
static uint32_t intel_rcp(uint32_t b)
{
    uint32_t e = (b >> 23) & 255, s = b & 0x80000000u, m = b & 0x7fffff;
    if (e == 255 && m) return b | 0x400000;
    if (e >= 253) return s;
    if (e == 0) return s | 0x7f800000;
    return s | (rcp_tab[m >> RCP_SHIFT] - ((int)(e - 127) << 23));
}
static uint32_t intel_rsqrt(uint32_t b)
{
    int e = (b >> 23) & 255, k = (e + 1) & 1; uint32_t m = b & 0x7fffff;
    if (e == 255 && m) return b | 0x400000;
    if (e == 0) return (b & 0x80000000u) | 0x7f800000;
    if (b >> 31) return 0xffc00000;
    if (e == 255) return 0;
    return rsq_tab[k][m >> RSQ_SHIFT] - (((e - 127 - k) / 2) << 23);
}
