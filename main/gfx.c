#include "gfx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_attr.h"

/* Pull in precomputed trig & palette LUTs */
const int16_t g_sin256[256] = {
        0,   101,   201,   301,   401,   501,   601,   700,   799,   897,   995,  1092,  1189,  1285,  1380,  1474,
     1567,  1660,  1751,  1842,  1931,  2019,  2106,  2191,  2276,  2359,  2440,  2520,  2598,  2675,  2751,  2824,
     2896,  2967,  3035,  3102,  3166,  3229,  3290,  3349,  3406,  3461,  3513,  3564,  3612,  3659,  3703,  3745,
     3784,  3822,  3857,  3889,  3920,  3948,  3973,  3996,  4017,  4036,  4052,  4065,  4076,  4085,  4091,  4095,
     4096,  4095,  4091,  4085,  4076,  4065,  4052,  4036,  4017,  3996,  3973,  3948,  3920,  3889,  3857,  3822,
     3784,  3745,  3703,  3659,  3612,  3564,  3513,  3461,  3406,  3349,  3290,  3229,  3166,  3102,  3035,  2967,
     2896,  2824,  2751,  2675,  2598,  2520,  2440,  2359,  2276,  2191,  2106,  2019,  1931,  1842,  1751,  1660,
     1567,  1474,  1380,  1285,  1189,  1092,   995,   897,   799,   700,   601,   501,   401,   301,   201,   101,
        0,  -101,  -201,  -301,  -401,  -501,  -601,  -700,  -799,  -897,  -995, -1092, -1189, -1285, -1380, -1474,
    -1567, -1660, -1751, -1842, -1931, -2019, -2106, -2191, -2276, -2359, -2440, -2520, -2598, -2675, -2751, -2824,
    -2896, -2967, -3035, -3102, -3166, -3229, -3290, -3349, -3406, -3461, -3513, -3564, -3612, -3659, -3703, -3745,
    -3784, -3822, -3857, -3889, -3920, -3948, -3973, -3996, -4017, -4036, -4052, -4065, -4076, -4085, -4091, -4095,
    -4096, -4095, -4091, -4085, -4076, -4065, -4052, -4036, -4017, -3996, -3973, -3948, -3920, -3889, -3857, -3822,
    -3784, -3745, -3703, -3659, -3612, -3564, -3513, -3461, -3406, -3349, -3290, -3229, -3166, -3102, -3035, -2967,
    -2896, -2824, -2751, -2675, -2598, -2520, -2440, -2359, -2276, -2191, -2106, -2019, -1931, -1842, -1751, -1660,
    -1567, -1474, -1380, -1285, -1189, -1092,  -995,  -897,  -799,  -700,  -601,  -501,  -401,  -301,  -201,  -101,
};

const uint8_t g_bayer4x4[4][4] = {
    { 0,  8,  2, 10},
    {12,  4, 14,  6},
    { 3, 11,  1,  9},
    {15,  7, 13,  5},
};

const uint16_t g_pal_plasma[256] = {
    0x0824, 0x0825, 0x0825, 0x0825, 0x0825, 0x1025, 0x1026, 0x1026, 0x1026, 0x1026, 0x1026, 0x1027,
    0x1027, 0x1827, 0x1827, 0x1827, 0x1828, 0x1828, 0x1828, 0x1828, 0x2028, 0x2029, 0x2029, 0x2029,
    0x2029, 0x2029, 0x202a, 0x282a, 0x282a, 0x282a, 0x282a, 0x282b, 0x282b, 0x284b, 0x304b, 0x304b,
    0x304c, 0x304c, 0x304c, 0x304c, 0x304c, 0x304d, 0x384d, 0x384d, 0x384d, 0x384d, 0x384e, 0x384e,
    0x384e, 0x404e, 0x404e, 0x404f, 0x404f, 0x404f, 0x404f, 0x404f, 0x4850, 0x4850, 0x4850, 0x4850,
    0x504f, 0x506f, 0x506f, 0x506f, 0x586f, 0x586f, 0x586f, 0x586f, 0x606f, 0x606f, 0x606f, 0x608f,
    0x688f, 0x688f, 0x688f, 0x688f, 0x708f, 0x708f, 0x708f, 0x708f, 0x788f, 0x788f, 0x78af, 0x78af,
    0x80af, 0x80af, 0x80af, 0x80af, 0x88af, 0x88af, 0x88af, 0x88af, 0x90af, 0x90cf, 0x90cf, 0x90cf,
    0x98cf, 0x98cf, 0x98cf, 0x98cf, 0xa0cf, 0xa0cf, 0xa0cf, 0xa0ef, 0xa8ef, 0xa8ef, 0xa8ee, 0xa8ee,
    0xb0ee, 0xb0ee, 0xb0ee, 0xb0ee, 0xb8ee, 0xb8ee, 0xb90e, 0xb90e, 0xb90e, 0xc10e, 0xc12e, 0xc12e,
    0xc12d, 0xc14d, 0xc14d, 0xc16d, 0xc16d, 0xc16d, 0xc18d, 0xc98c, 0xc98c, 0xc9ac, 0xc9ac, 0xc9ac,
    0xc9cc, 0xc9cb, 0xc9cb, 0xc9eb, 0xd1eb, 0xd1eb, 0xd20b, 0xd20b, 0xd20a, 0xd22a, 0xd22a, 0xd22a,
    0xd24a, 0xd24a, 0xda69, 0xda69, 0xda69, 0xda89, 0xda89, 0xda89, 0xdaa8, 0xdaa8, 0xdaa8, 0xe2c8,
    0xe2c8, 0xe2c8, 0xe2e8, 0xe2e7, 0xe2e7, 0xe307, 0xe307, 0xe307, 0xe327, 0xeb26, 0xeb26, 0xeb46,
    0xeb46, 0xeb66, 0xeb66, 0xeb66, 0xeb85, 0xeb85, 0xf385, 0xf3a5, 0xf3a5, 0xf3a5, 0xf3c4, 0xf3c4,
    0xf3c4, 0xf3e4, 0xf3e4, 0xf3e4, 0xfc04, 0xfc04, 0xfc24, 0xfc24, 0xfc45, 0xfc45, 0xfc45, 0xfc65,
    0xfc66, 0xfc86, 0xfc86, 0xfca7, 0xfca7, 0xfca7, 0xfcc7, 0xfcc8, 0xfce8, 0xfce8, 0xfd08, 0xfd09,
    0xfd09, 0xfd29, 0xfd29, 0xfd4a, 0xfd4a, 0xfd6a, 0xfd6a, 0xfd8b, 0xfd8b, 0xfd8b, 0xfdab, 0xfdac,
    0xfdcc, 0xfdcc, 0xfdec, 0xfded, 0xfded, 0xfe0d, 0xfe0e, 0xfe2e, 0xfe2e, 0xfe4e, 0xfe4f, 0xfe4f,
    0xfe6f, 0xfe6f, 0xfe90, 0xfe90, 0xfeb0, 0xfeb0, 0xfed1, 0xfed1, 0xfed1, 0xfef1, 0xfef2, 0xff12,
    0xff12, 0xff32, 0xff33, 0xff33, 0xff53, 0xff53, 0xff74, 0xff74, 0xff94, 0xff95, 0xff95, 0xffb5,
    0xffb5, 0xffd6, 0xffd6, 0xfff6,
};

const uint16_t g_pal_ocean[256] = {
    0x0043, 0x0043, 0x0043, 0x0063, 0x0064, 0x0064, 0x0064, 0x0064, 0x0064, 0x0064, 0x0064, 0x0085,
    0x0085, 0x0085, 0x0085, 0x0085, 0x0085, 0x0085, 0x00a5, 0x00a6, 0x00a6, 0x00a6, 0x00a6, 0x00a6,
    0x00a6, 0x00a6, 0x00c7, 0x00c7, 0x00c7, 0x00c7, 0x00c7, 0x00c7, 0x00c7, 0x00e7, 0x00e8, 0x00e8,
    0x00e8, 0x00e8, 0x00e8, 0x00e8, 0x00e8, 0x0109, 0x0109, 0x0109, 0x0109, 0x0109, 0x0109, 0x0109,
    0x0129, 0x012a, 0x012a, 0x012a, 0x012a, 0x012a, 0x012a, 0x012a, 0x014b, 0x014b, 0x014b, 0x014b,
    0x014b, 0x014b, 0x014b, 0x016b, 0x016c, 0x016c, 0x016c, 0x016c, 0x016c, 0x016c, 0x016c, 0x018d,
    0x018d, 0x018d, 0x01ad, 0x01ad, 0x01ad, 0x01cd, 0x01ce, 0x01ce, 0x01ee, 0x01ee, 0x0a0e, 0x0a0f,
    0x0a0f, 0x0a2f, 0x0a2f, 0x0a4f, 0x0a4f, 0x0a50, 0x0a70, 0x0a70, 0x0a70, 0x0a90, 0x0a90, 0x0ab1,
    0x0ab1, 0x0ab1, 0x0ad1, 0x0ad1, 0x0ad1, 0x0af2, 0x0af2, 0x0b12, 0x0b12, 0x0b12, 0x0b32, 0x0b33,
    0x0b33, 0x0b53, 0x0b53, 0x0b73, 0x0b73, 0x0b74, 0x0b94, 0x0b94, 0x0b94, 0x0bb4, 0x0bb4, 0x0bd5,
    0x0bd5, 0x0bd5, 0x0bf5, 0x0bf5, 0x0bf5, 0x0c16, 0x0c16, 0x0c36, 0x0c36, 0x0c36, 0x0c56, 0x0c57,
    0x0c77, 0x0c77, 0x0c77, 0x0c97, 0x0c97, 0x1498, 0x14b8, 0x14b8, 0x14d8, 0x14d8, 0x14d8, 0x14f8,
    0x14f8, 0x14f8, 0x1519, 0x1d19, 0x1d19, 0x1d39, 0x1d39, 0x1d39, 0x1d39, 0x2559, 0x2559, 0x2559,
    0x2579, 0x257a, 0x257a, 0x2d9a, 0x2d9a, 0x2d9a, 0x2dba, 0x2dba, 0x2dba, 0x2dda, 0x35da, 0x35da,
    0x35fa, 0x35fb, 0x35fb, 0x361b, 0x3e1b, 0x3e1b, 0x3e3b, 0x3e3b, 0x3e3b, 0x3e5b, 0x3e5b, 0x465b,
    0x467b, 0x467c, 0x467c, 0x469c, 0x469c, 0x4e9c, 0x4ebc, 0x4ebc, 0x4ebc, 0x4edc, 0x4edc, 0x56dc,
    0x56fd, 0x56fd, 0x56fd, 0x571d, 0x571d, 0x571d, 0x5f3d, 0x5f3d, 0x5f3d, 0x5f5d, 0x5f5d, 0x5f5d,
    0x677e, 0x677e, 0x677e, 0x6f7e, 0x6f7e, 0x6f7e, 0x777e, 0x777e, 0x7f7e, 0x7f7e, 0x7f9e, 0x879e,
    0x879e, 0x879e, 0x8f9e, 0x8f9e, 0x979e, 0x979e, 0x979e, 0x9f9e, 0x9f9e, 0x9fbe, 0xa7be, 0xa7be,
    0xafbe, 0xafbe, 0xafbf, 0xb7bf, 0xb7bf, 0xb7bf, 0xbfbf, 0xbfdf, 0xbfdf, 0xc7df, 0xc7df, 0xcfdf,
    0xcfdf, 0xcfdf, 0xd7df, 0xd7df, 0xd7df, 0xdfdf, 0xdfff, 0xe7ff, 0xe7ff, 0xe7ff, 0xefff, 0xefff,
    0xefff, 0xf7ff, 0xf7ff, 0xffff,
};

const uint16_t g_pal_inferno[256] = {
    0x0001, 0x0001, 0x0001, 0x0001, 0x0801, 0x0801, 0x0801, 0x0801, 0x0801, 0x0801, 0x0801, 0x0802,
    0x0802, 0x0802, 0x1002, 0x1002, 0x1022, 0x1022, 0x1022, 0x1022, 0x1022, 0x1022, 0x1023, 0x1823,
    0x1823, 0x1823, 0x1823, 0x1823, 0x1823, 0x1823, 0x1823, 0x1823, 0x2023, 0x2024, 0x2024, 0x2024,
    0x2024, 0x2024, 0x2024, 0x2024, 0x2024, 0x2824, 0x2824, 0x2824, 0x2825, 0x2825, 0x2825, 0x2825,
    0x2825, 0x2825, 0x3025, 0x3025, 0x3025, 0x3025, 0x3025, 0x3026, 0x3026, 0x3046, 0x3046, 0x3846,
    0x3846, 0x3846, 0x3846, 0x3846, 0x3846, 0x4046, 0x4046, 0x4046, 0x4046, 0x4846, 0x4845, 0x4865,
    0x4865, 0x5065, 0x5065, 0x5065, 0x5065, 0x5065, 0x5865, 0x5865, 0x5865, 0x5885, 0x6085, 0x6085,
    0x6085, 0x6085, 0x6884, 0x6884, 0x6884, 0x6884, 0x6884, 0x70a4, 0x70a4, 0x70a4, 0x70a4, 0x78a4,
    0x78a4, 0x78a4, 0x78a4, 0x80a4, 0x80a4, 0x80c4, 0x80c3, 0x80c3, 0x88c3, 0x88c3, 0x88c3, 0x88c3,
    0x90c3, 0x90c3, 0x90c3, 0x90e3, 0x90e3, 0x98e3, 0x98e3, 0x98e3, 0x98e3, 0xa0e2, 0xa0e2, 0xa0e2,
    0xa0e2, 0xa8e2, 0xa902, 0xa902, 0xa902, 0xa902, 0xb102, 0xb102, 0xb102, 0xb122, 0xb122, 0xb942,
    0xb942, 0xb962, 0xb962, 0xb962, 0xb982, 0xb982, 0xb9a2, 0xc1a2, 0xc1c2, 0xc1c2, 0xc1e2, 0xc1e2,
    0xc1e2, 0xc202, 0xc202, 0xca22, 0xca22, 0xca42, 0xca42, 0xca42, 0xca62, 0xca62, 0xca82, 0xd282,
    0xd2a2, 0xd2a2, 0xd2c2, 0xd2c2, 0xd2c2, 0xd2e2, 0xd2e2, 0xdb02, 0xdb02, 0xdb22, 0xdb22, 0xdb42,
    0xdb42, 0xdb42, 0xdb62, 0xe362, 0xe382, 0xe382, 0xe3a2, 0xe3a2, 0xe3c2, 0xe3c2, 0xe3c2, 0xebe2,
    0xebe2, 0xec02, 0xec02, 0xec22, 0xec22, 0xec22, 0xec42, 0xf442, 0xf462, 0xf462, 0xf482, 0xf482,
    0xf4a2, 0xf4a2, 0xf4a2, 0xfcc2, 0xfcc2, 0xfce2, 0xfce2, 0xfd02, 0xfd03, 0xfd23, 0xfd24, 0xfd24,
    0xfd45, 0xfd45, 0xfd65, 0xfd66, 0xfd66, 0xfd87, 0xfd87, 0xfda8, 0xfda8, 0xfdc9, 0xfdc9, 0xfdc9,
    0xfdea, 0xfdea, 0xfe0b, 0xfe0b, 0xfe2c, 0xfe2c, 0xfe2d, 0xfe4d, 0xfe4d, 0xfe6e, 0xfe6e, 0xfe8f,
    0xfe8f, 0xfe90, 0xfeb0, 0xfeb0, 0xfed1, 0xfed1, 0xfed2, 0xfef2, 0xfef3, 0xff13, 0xff14, 0xff34,
    0xff34, 0xff35, 0xff55, 0xff56, 0xff76, 0xff77, 0xff97, 0xff98, 0xff98, 0xffb8, 0xffb9, 0xffd9,
    0xffda, 0xfffa, 0xfffb, 0xfffb,
};

const uint16_t g_pal_aurora[256] = {
    0x0042, 0x0042, 0x0043, 0x0043, 0x0063, 0x0063, 0x0063, 0x0063, 0x0083, 0x0084, 0x0084, 0x0084,
    0x0084, 0x00a4, 0x00a4, 0x00a4, 0x00a5, 0x00c5, 0x00c5, 0x00c5, 0x00c5, 0x00e5, 0x00e5, 0x00e5,
    0x00e6, 0x0106, 0x0106, 0x0106, 0x0906, 0x0906, 0x0926, 0x0927, 0x0927, 0x0927, 0x0947, 0x0947,
    0x0947, 0x0947, 0x0968, 0x0968, 0x0968, 0x0968, 0x0988, 0x0988, 0x0988, 0x0988, 0x0989, 0x09a9,
    0x09a9, 0x09a9, 0x09a9, 0x09c9, 0x09c9, 0x09ca, 0x09ca, 0x09ea, 0x09ea, 0x09ea, 0x09ea, 0x0a0a,
    0x0a0b, 0x0a0b, 0x0a0b, 0x0a0b, 0x0a2b, 0x0a2b, 0x0a4b, 0x0a4b, 0x0a6b, 0x0a6c, 0x0a8c, 0x0a8c,
    0x0aac, 0x0aac, 0x0acc, 0x0acc, 0x0aec, 0x0aec, 0x0b0d, 0x0b0d, 0x0b2d, 0x0b4d, 0x0b4d, 0x0b6d,
    0x136d, 0x138d, 0x138d, 0x13ad, 0x13ae, 0x13ce, 0x13ce, 0x13ee, 0x13ee, 0x140e, 0x140e, 0x142e,
    0x142e, 0x144e, 0x144f, 0x146f, 0x146f, 0x148f, 0x148f, 0x14af, 0x14af, 0x14cf, 0x14cf, 0x14ef,
    0x14f0, 0x1510, 0x1510, 0x1530, 0x1550, 0x1550, 0x1570, 0x1570, 0x1590, 0x1590, 0x15b1, 0x15b1,
    0x15d1, 0x15d1, 0x15f1, 0x15f1, 0x1611, 0x1611, 0x1631, 0x1631, 0x1652, 0x1652, 0x1e72, 0x1e72,
    0x1e92, 0x1e92, 0x1e92, 0x1e73, 0x1e73, 0x1e53, 0x2653, 0x2653, 0x2634, 0x2634, 0x2634, 0x2e14,
    0x2e14, 0x2df5, 0x2df5, 0x2df5, 0x35d5, 0x35d5, 0x35d6, 0x35b6, 0x35b6, 0x3d96, 0x3d96, 0x3d97,
    0x3d77, 0x3d77, 0x4577, 0x4557, 0x4558, 0x4538, 0x4538, 0x4d38, 0x4d18, 0x4d19, 0x4d19, 0x4cf9,
    0x54f9, 0x54d9, 0x54da, 0x54da, 0x54ba, 0x54ba, 0x5cba, 0x5c9b, 0x5c9b, 0x5c7b, 0x5c7b, 0x647b,
    0x645c, 0x645c, 0x643c, 0x643c, 0x6c3c, 0x6c1d, 0x6c1d, 0x6c1d, 0x6bfd, 0x73fd, 0x73de, 0x73de,
    0x73de, 0x73be, 0x7bbe, 0x7bbf, 0x7b9f, 0x7b9f, 0x7b7f, 0x837f, 0x839f, 0x839f, 0x83bf, 0x8bbf,
    0x8bbf, 0x8bdf, 0x93df, 0x93ff, 0x93ff, 0x941f, 0x9c1f, 0x9c3f, 0x9c3f, 0xa43f, 0xa45f, 0xa45f,
    0xa47f, 0xac7f, 0xac9f, 0xac9f, 0xb4bf, 0xb4bf, 0xb4bf, 0xb4df, 0xbcdf, 0xbcff, 0xbcff, 0xc51f,
    0xc51f, 0xc53f, 0xc53f, 0xcd3f, 0xcd5f, 0xcd5f, 0xcd7f, 0xd57f, 0xd59f, 0xd59f, 0xddbf, 0xddbf,
    0xddbf, 0xdddf, 0xe5df, 0xe5ff, 0xe5ff, 0xee1f, 0xee1f, 0xee3f, 0xee3f, 0xf63f, 0xf65f, 0xf65f,
    0xfe7f, 0xfe7f, 0xfe9f, 0xfe9f,
};

const uint16_t g_pal_mercury[256] = {
    0x0862, 0x0862, 0x0862, 0x0862, 0x0862, 0x0863, 0x0883, 0x0883, 0x0883, 0x0883, 0x0883, 0x0883,
    0x0883, 0x08a3, 0x08a3, 0x08a4, 0x08a4, 0x10a4, 0x10a4, 0x10a4, 0x10c4, 0x10c4, 0x10c4, 0x10c4,
    0x10c4, 0x10c5, 0x10e5, 0x10e5, 0x10e5, 0x10e5, 0x10e5, 0x10e5, 0x10e5, 0x1105, 0x1106, 0x1906,
    0x1906, 0x1906, 0x1906, 0x1906, 0x1926, 0x1926, 0x1926, 0x1926, 0x1927, 0x1927, 0x1947, 0x1947,
    0x1947, 0x1947, 0x1947, 0x1947, 0x1947, 0x2167, 0x2168, 0x2168, 0x2168, 0x2168, 0x2168, 0x2168,
    0x2188, 0x2188, 0x2188, 0x2188, 0x2189, 0x2189, 0x21a9, 0x21a9, 0x21a9, 0x21a9, 0x21a9, 0x29a9,
    0x29a9, 0x29c9, 0x29ca, 0x29ca, 0x29ca, 0x29ca, 0x29ea, 0x29ea, 0x29ea, 0x2a0b, 0x320b, 0x320b,
    0x320b, 0x322b, 0x322b, 0x322c, 0x324c, 0x324c, 0x3a4c, 0x3a6c, 0x3a6c, 0x3a6d, 0x3a8d, 0x3a8d,
    0x3a8d, 0x428d, 0x42ad, 0x42ae, 0x42ae, 0x42ce, 0x42ce, 0x42ce, 0x42ee, 0x4aef, 0x4aef, 0x4aef,
    0x4b0f, 0x4b0f, 0x4b0f, 0x4b30, 0x5330, 0x5330, 0x5350, 0x5350, 0x5350, 0x5371, 0x5371, 0x5b71,
    0x5b71, 0x5b91, 0x5b91, 0x5b92, 0x5bb2, 0x5bb2, 0x5bb2, 0x63d2, 0x63d2, 0x63d3, 0x63f3, 0x63f3,
    0x63f3, 0x63f3, 0x6c13, 0x6c14, 0x6c14, 0x6c34, 0x6c34, 0x6c34, 0x6c54, 0x6c55, 0x7455, 0x7475,
    0x7475, 0x7475, 0x7475, 0x7496, 0x7496, 0x7c96, 0x7cb6, 0x7cb6, 0x7cb6, 0x7cd7, 0x7cd7, 0x7cd7,
    0x84f7, 0x84f7, 0x84f7, 0x84f7, 0x8517, 0x8518, 0x8d18, 0x8d38, 0x8d38, 0x8d38, 0x8d58, 0x9558,
    0x9558, 0x9579, 0x9579, 0x9579, 0x9599, 0x9d99, 0x9d99, 0x9d99, 0x9db9, 0x9dba, 0x9dba, 0xa5da,
    0xa5da, 0xa5da, 0xa5fa, 0xa5fa, 0xadfa, 0xae1b, 0xae1b, 0xae1b, 0xae1b, 0xae3b, 0xb63b, 0xb63b,
    0xb65c, 0xb65c, 0xb65c, 0xb67c, 0xbe7c, 0xbe7c, 0xbe9c, 0xbe9c, 0xbe9d, 0xbebd, 0xc6bd, 0xc6bd,
    0xc6bd, 0xc6dd, 0xc6dd, 0xcedd, 0xcefe, 0xcefe, 0xcefe, 0xcf1e, 0xcf1e, 0xd71e, 0xd73e, 0xd73e,
    0xd73e, 0xd73e, 0xd73e, 0xd73e, 0xdf5e, 0xdf5f, 0xdf5f, 0xdf5f, 0xdf5f, 0xdf5f, 0xdf7f, 0xe77f,
    0xe77f, 0xe77f, 0xe77f, 0xe77f, 0xe79f, 0xe79f, 0xef9f, 0xef9f, 0xef9f, 0xef9f, 0xefbf, 0xefbf,
    0xefbf, 0xf7bf, 0xf7bf, 0xf7bf, 0xf7df, 0xf7df, 0xf7df, 0xf7df, 0xf7df, 0xffdf, 0xffff, 0xffff,
    0xffff, 0xffff, 0xffff, 0xffff,
};

/* Standard 5x7 ASCII bitmap font (ASCII 32..126), column-major, bit 0 = top row */
static const uint8_t s_font5x7[95][5] = {
    {0x00,0x00,0x00,0x00,0x00}, /* ' ' */
    {0x00,0x00,0x5F,0x00,0x00}, /* '!' */
    {0x00,0x07,0x00,0x07,0x00}, /* '"' */
    {0x14,0x7F,0x14,0x7F,0x14}, /* '#' */
    {0x24,0x2A,0x7F,0x2A,0x12}, /* '$' */
    {0x23,0x13,0x08,0x64,0x62}, /* '%' */
    {0x36,0x49,0x55,0x22,0x50}, /* '&' */
    {0x00,0x05,0x03,0x00,0x00}, /* ''' */
    {0x00,0x1C,0x22,0x41,0x00}, /* '(' */
    {0x00,0x41,0x22,0x1C,0x00}, /* ')' */
    {0x14,0x08,0x3E,0x08,0x14}, /* '*' */
    {0x08,0x08,0x3E,0x08,0x08}, /* '+' */
    {0x00,0x50,0x30,0x00,0x00}, /* ',' */
    {0x08,0x08,0x08,0x08,0x08}, /* '-' */
    {0x00,0x60,0x60,0x00,0x00}, /* '.' */
    {0x20,0x10,0x08,0x04,0x02}, /* '/' */
    {0x3E,0x51,0x49,0x45,0x3E}, /* '0' */
    {0x00,0x42,0x7F,0x40,0x00}, /* '1' */
    {0x42,0x61,0x51,0x49,0x46}, /* '2' */
    {0x21,0x41,0x45,0x4B,0x31}, /* '3' */
    {0x18,0x14,0x12,0x7F,0x10}, /* '4' */
    {0x27,0x45,0x45,0x45,0x39}, /* '5' */
    {0x3C,0x4A,0x49,0x49,0x30}, /* '6' */
    {0x01,0x71,0x09,0x05,0x03}, /* '7' */
    {0x36,0x49,0x49,0x49,0x36}, /* '8' */
    {0x06,0x49,0x49,0x29,0x1E}, /* '9' */
    {0x00,0x36,0x36,0x00,0x00}, /* ':' */
    {0x00,0x56,0x36,0x00,0x00}, /* ';' */
    {0x08,0x14,0x22,0x41,0x00}, /* '<' */
    {0x14,0x14,0x14,0x14,0x14}, /* '=' */
    {0x00,0x41,0x22,0x14,0x08}, /* '>' */
    {0x02,0x01,0x51,0x09,0x06}, /* '?' */
    {0x32,0x49,0x79,0x41,0x3E}, /* '@' */
    {0x7E,0x11,0x11,0x11,0x7E}, /* 'A' */
    {0x7F,0x49,0x49,0x49,0x36}, /* 'B' */
    {0x3E,0x41,0x41,0x41,0x22}, /* 'C' */
    {0x7F,0x41,0x41,0x22,0x1C}, /* 'D' */
    {0x7F,0x49,0x49,0x49,0x41}, /* 'E' */
    {0x7F,0x09,0x09,0x09,0x01}, /* 'F' */
    {0x3E,0x41,0x49,0x49,0x7A}, /* 'G' */
    {0x7F,0x08,0x08,0x08,0x7F}, /* 'H' */
    {0x00,0x41,0x7F,0x41,0x00}, /* 'I' */
    {0x20,0x40,0x41,0x3F,0x01}, /* 'J' */
    {0x7F,0x08,0x14,0x22,0x41}, /* 'K' */
    {0x7F,0x40,0x40,0x40,0x40}, /* 'L' */
    {0x7F,0x02,0x0C,0x02,0x7F}, /* 'M' */
    {0x7F,0x04,0x08,0x10,0x7F}, /* 'N' */
    {0x3E,0x41,0x41,0x41,0x3E}, /* 'O' */
    {0x7F,0x09,0x09,0x09,0x06}, /* 'P' */
    {0x3E,0x41,0x51,0x21,0x5E}, /* 'Q' */
    {0x7F,0x09,0x19,0x29,0x46}, /* 'R' */
    {0x46,0x49,0x49,0x49,0x31}, /* 'S' */
    {0x01,0x01,0x7F,0x01,0x01}, /* 'T' */
    {0x3F,0x40,0x40,0x40,0x3F}, /* 'U' */
    {0x1F,0x20,0x40,0x20,0x1F}, /* 'V' */
    {0x3F,0x40,0x38,0x40,0x3F}, /* 'W' */
    {0x63,0x14,0x08,0x14,0x63}, /* 'X' */
    {0x07,0x08,0x70,0x08,0x07}, /* 'Y' */
    {0x61,0x51,0x49,0x45,0x43}, /* 'Z' */
    {0x00,0x7F,0x41,0x41,0x00}, /* '[' */
    {0x02,0x04,0x08,0x10,0x20}, /* '\' */
    {0x00,0x41,0x41,0x7F,0x00}, /* ']' */
    {0x04,0x02,0x01,0x02,0x04}, /* '^' */
    {0x40,0x40,0x40,0x40,0x40}, /* '_' */
    {0x00,0x01,0x02,0x04,0x00}, /* '`' */
    {0x20,0x54,0x54,0x54,0x78}, /* 'a' */
    {0x7F,0x48,0x44,0x44,0x38}, /* 'b' */
    {0x38,0x44,0x44,0x44,0x20}, /* 'c' */
    {0x38,0x44,0x44,0x48,0x7F}, /* 'd' */
    {0x38,0x54,0x54,0x54,0x18}, /* 'e' */
    {0x08,0x7E,0x09,0x01,0x02}, /* 'f' */
    {0x0C,0x52,0x52,0x52,0x3E}, /* 'g' */
    {0x7F,0x08,0x04,0x04,0x78}, /* 'h' */
    {0x00,0x44,0x7D,0x40,0x00}, /* 'i' */
    {0x20,0x40,0x44,0x3D,0x00}, /* 'j' */
    {0x7F,0x10,0x28,0x44,0x00}, /* 'k' */
    {0x00,0x41,0x7F,0x40,0x00}, /* 'l' */
    {0x7C,0x04,0x18,0x04,0x78}, /* 'm' */
    {0x7C,0x08,0x04,0x04,0x78}, /* 'n' */
    {0x38,0x44,0x44,0x44,0x38}, /* 'o' */
    {0x7C,0x14,0x14,0x14,0x08}, /* 'p' */
    {0x08,0x14,0x14,0x18,0x7C}, /* 'q' */
    {0x7C,0x08,0x04,0x04,0x08}, /* 'r' */
    {0x48,0x54,0x54,0x54,0x20}, /* 's' */
    {0x04,0x3F,0x44,0x40,0x20}, /* 't' */
    {0x3C,0x40,0x40,0x20,0x7C}, /* 'u' */
    {0x1C,0x20,0x40,0x20,0x1C}, /* 'v' */
    {0x3C,0x40,0x30,0x40,0x3C}, /* 'w' */
    {0x44,0x28,0x10,0x28,0x44}, /* 'x' */
    {0x0C,0x50,0x50,0x50,0x3C}, /* 'y' */
    {0x44,0x64,0x54,0x4C,0x44}, /* 'z' */
    {0x00,0x08,0x36,0x41,0x00}, /* '{' */
    {0x00,0x00,0x7F,0x00,0x00}, /* '|' */
    {0x00,0x41,0x36,0x08,0x00}, /* '}' */
    {0x10,0x08,0x08,0x10,0x08}, /* '~' */
};

static int s_off_x = 0;
static int s_off_y = 0;

void gfx_set_offset(int ox, int oy) {
    s_off_x = ox;
    s_off_y = oy;
}

void gfx_get_offset(int *ox, int *oy) {
    if (ox) *ox = s_off_x;
    if (oy) *oy = s_off_y;
}

uint16_t hsv565(uint8_t h, uint8_t s, uint8_t v) {
    if (s == 0) {
        return rgb565(v, v, v);
    }
    uint8_t region = h / 43;
    uint8_t rem = (h - (region * 43)) * 6;
    uint8_t p = (uint8_t)(((uint16_t)v * (255 - s)) >> 8);
    uint8_t q = (uint8_t)(((uint16_t)v * (255 - (((uint16_t)s * rem) >> 8))) >> 8);
    uint8_t t = (uint8_t)(((uint16_t)v * (255 - (((uint16_t)s * (255 - rem)) >> 8))) >> 8);
    switch (region) {
        case 0:  return rgb565(v, t, p);
        case 1:  return rgb565(q, v, p);
        case 2:  return rgb565(p, v, t);
        case 3:  return rgb565(p, q, v);
        case 4:  return rgb565(t, p, v);
        default: return rgb565(v, p, q);
    }
}

void IRAM_ATTR gfx_clear(uint16_t *fb, uint16_t color) {
    uint32_t pair = (uint32_t)color | ((uint32_t)color << 16);
    uint32_t *p = (uint32_t *)fb;
    int n = (SCREEN_W * SCREEN_H) / 2;
    for (int i = 0; i < n; i++) {
        p[i] = pair;
    }
}

void gfx_pixel(uint16_t *fb, int x, int y, uint16_t color) {
    x += s_off_x;
    y += s_off_y;
    if ((unsigned)x < SCREEN_W && (unsigned)y < SCREEN_H) {
        fb[y * SCREEN_W + x] = color;
    }
}

void gfx_pixel_add(uint16_t *fb, int x, int y, uint16_t color) {
    x += s_off_x;
    y += s_off_y;
    if ((unsigned)x < SCREEN_W && (unsigned)y < SCREEN_H) {
        int idx = y * SCREEN_W + x;
        fb[idx] = add565(fb[idx], color);
    }
}

void gfx_pixel_blend(uint16_t *fb, int x, int y, uint16_t color, uint8_t alpha) {
    x += s_off_x;
    y += s_off_y;
    if ((unsigned)x < SCREEN_W && (unsigned)y < SCREEN_H) {
        int idx = y * SCREEN_W + x;
        fb[idx] = blend565(fb[idx], color, alpha);
    }
}

static inline void raw_hline(uint16_t *fb, int x, int y, int w, uint16_t color) {
    if ((unsigned)y >= SCREEN_H || w <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (x + w > SCREEN_W) w = SCREEN_W - x;
    if (w <= 0) return;
    uint16_t *row = fb + y * SCREEN_W + x;
    if (((uintptr_t)row & 3U) && w > 0) {
        *row++ = color;
        w--;
    }
    uint32_t pair = (uint32_t)color | ((uint32_t)color << 16);
    uint32_t *row32 = (uint32_t *)row;
    int pairs = w >> 1;
    for (int i = 0; i < pairs; i++) {
        row32[i] = pair;
    }
    if (w & 1) {
        row[w - 1] = color;
    }
}

static inline void raw_hline_blend(uint16_t *fb, int x, int y, int w, uint16_t color, uint8_t alpha) {
    if ((unsigned)y >= SCREEN_H || w <= 0 || alpha == 0) return;
    if (alpha == 255) { raw_hline(fb, x, y, w, color); return; }
    if (x < 0) { w += x; x = 0; }
    if (x + w > SCREEN_W) w = SCREEN_W - x;
    if (w <= 0) return;
    uint32_t a5 = (alpha + 4) >> 3;
    if (a5 == 0) return;
    uint32_t s = (color | ((uint32_t)color << 16)) & 0x07E0F81FU;
    uint16_t *row = fb + y * SCREEN_W + x;
    for (int i = 0; i < w; i++) {
        uint16_t dst = row[i];
        uint32_t d = (dst | ((uint32_t)dst << 16)) & 0x07E0F81FU;
        uint32_t res = ((((s - d) * a5) >> 5) + d) & 0x07E0F81FU;
        row[i] = (uint16_t)(res | (res >> 16));
    }
}

void gfx_hline(uint16_t *fb, int x, int y, int w, uint16_t color) {
    raw_hline(fb, x + s_off_x, y + s_off_y, w, color);
}

void gfx_hline_blend(uint16_t *fb, int x, int y, int w, uint16_t color, uint8_t alpha) {
    raw_hline_blend(fb, x + s_off_x, y + s_off_y, w, color, alpha);
}

void gfx_vline(uint16_t *fb, int x, int y, int h, uint16_t color) {
    x += s_off_x;
    y += s_off_y;
    if ((unsigned)x >= SCREEN_W || h <= 0) return;
    if (y < 0) { h += y; y = 0; }
    if (y + h > SCREEN_H) h = SCREEN_H - y;
    if (h <= 0) return;
    uint16_t *p = fb + y * SCREEN_W + x;
    for (int i = 0; i < h; i++) {
        *p = color;
        p += SCREEN_W;
    }
}

void IRAM_ATTR gfx_fill_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t color) {
    x += s_off_x;
    y += s_off_y;
    if (w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCREEN_W) w = SCREEN_W - x;
    if (y + h > SCREEN_H) h = SCREEN_H - y;
    if (w <= 0 || h <= 0) return;
    for (int row = 0; row < h; row++) {
        raw_hline(fb, x, y + row, w, color);
    }
}

void IRAM_ATTR gfx_fill_rect_blend(uint16_t *fb, int x, int y, int w, int h, uint16_t color, uint8_t alpha) {
    x += s_off_x;
    y += s_off_y;
    if (w <= 0 || h <= 0 || alpha == 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCREEN_W) w = SCREEN_W - x;
    if (y + h > SCREEN_H) h = SCREEN_H - y;
    if (w <= 0 || h <= 0) return;
    for (int row = 0; row < h; row++) {
        raw_hline_blend(fb, x, y + row, w, color, alpha);
    }
}

void gfx_draw_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t color) {
    if (w <= 0 || h <= 0) return;
    gfx_hline(fb, x, y, w, color);
    gfx_hline(fb, x, y + h - 1, w, color);
    gfx_vline(fb, x, y, h, color);
    gfx_vline(fb, x + w - 1, y, h, color);
}

static inline void unpack565(uint16_t c, int *r, int *g, int *b) {
    int r5 = (c >> 11) & 0x1F;
    int g6 = (c >> 5) & 0x3F;
    int b5 = c & 0x1F;
    *r = (r5 << 3) | (r5 >> 2);
    *g = (g6 << 2) | (g6 >> 4);
    *b = (b5 << 3) | (b5 >> 2);
}

void IRAM_ATTR gfx_grad_v_dither(uint16_t *fb, int x, int y, int w, int h, uint16_t c_top, uint16_t c_bot) {
    x += s_off_x;
    y += s_off_y;
    if (w <= 0 || h <= 0) return;
    int r0, g0, b0, r1, g1, b1;
    unpack565(c_top, &r0, &g0, &b0);
    unpack565(c_bot, &r1, &g1, &b1);
    int y0 = y < 0 ? 0 : y;
    int y1 = (y + h > SCREEN_H) ? SCREEN_H : (y + h);
    int x0 = x < 0 ? 0 : x;
    int x1 = (x + w > SCREEN_W) ? SCREEN_W : (x + w);
    if (x0 >= x1 || y0 >= y1) return;

    int32_t denom = (h > 1) ? (h - 1) : 1;
    int32_t dr_q16 = ((r1 - r0) << 16) / denom;
    int32_t dg_q16 = ((g1 - g0) << 16) / denom;
    int32_t db_q16 = ((b1 - b0) << 16) / denom;
    int32_t r_q16 = (r0 << 16) + (y0 - y) * dr_q16;
    int32_t g_q16 = (g0 << 16) + (y0 - y) * dg_q16;
    int32_t b_q16 = (b0 << 16) + (y0 - y) * db_q16;

    for (int py = y0; py < y1; py++) {
        int rr = r_q16 >> 16;
        int gg = g_q16 >> 16;
        int bb = b_q16 >> 16;
        const uint8_t *brow = g_bayer4x4[py & 3];
        uint16_t pat[4];
        for (int k = 0; k < 4; k++) {
            int d = (int)brow[k] - 8;
            pat[k] = rgb565_clamp(rr + (d >> 1), gg + (d >> 2), bb + (d >> 1));
        }

        uint16_t *dst = fb + py * SCREEN_W;
        int px = x0;
        while (px < x1 && (((uintptr_t)&dst[px] & 3U) || (px & 3))) {
            dst[px] = pat[px & 3];
            px++;
        }
        uint32_t p01 = (uint32_t)pat[0] | ((uint32_t)pat[1] << 16);
        uint32_t p23 = (uint32_t)pat[2] | ((uint32_t)pat[3] << 16);
        uint32_t *dst32 = (uint32_t *)&dst[px];
        int rem4 = (x1 - px) >> 2;
        for (int k = 0; k < rem4; k++) {
            dst32[k * 2] = p01;
            dst32[k * 2 + 1] = p23;
        }
        px += rem4 * 4;
        while (px < x1) {
            dst[px] = pat[px & 3];
            px++;
        }

        r_q16 += dr_q16;
        g_q16 += dg_q16;
        b_q16 += db_q16;
    }
}

void gfx_grad_h_dither(uint16_t *fb, int x, int y, int w, int h, uint16_t c_left, uint16_t c_right) {
    x += s_off_x;
    y += s_off_y;
    if (w <= 0 || h <= 0) return;
    int r0, g0, b0, r1, g1, b1;
    unpack565(c_left, &r0, &g0, &b0);
    unpack565(c_right, &r1, &g1, &b1);
    int y0 = y < 0 ? 0 : y;
    int y1 = (y + h > SCREEN_H) ? SCREEN_H : (y + h);
    int x0 = x < 0 ? 0 : x;
    int x1 = (x + w > SCREEN_W) ? SCREEN_W : (x + w);
    if (x0 >= x1 || y0 >= y1) return;
    int denom = (w > 1) ? (w - 1) : 1;

    for (int py = y0; py < y1; py++) {
        const uint8_t *brow = g_bayer4x4[py & 3];
        uint16_t *dst = fb + py * SCREEN_W;
        for (int px = x0; px < x1; px++) {
            int dx = px - x;
            int rr = r0 + ((r1 - r0) * dx) / denom;
            int gg = g0 + ((g1 - g0) * dx) / denom;
            int bb = b0 + ((b1 - b0) * dx) / denom;
            int d = (int)brow[px & 3] - 8;
            dst[px] = rgb565_clamp(rr + (d >> 1), gg + (d >> 2), bb + (d >> 1));
        }
    }
}

/* Compute exact symmetric corner inset for a rounded rect of height h and radius r */
static inline int rrect_inset(int row, int h, int r) {
    int dy = 0;
    if (row < r) {
        dy = r - row;
    } else if (row >= h - r) {
        dy = row - (h - 1 - r);
    } else {
        return 0;
    }
    int r4 = 4 * r * r;
    int d2y = (2 * dy + 1) * (2 * dy + 1);
    int dx = 0;
    while ((2 * dx + 3) * (2 * dx + 3) + d2y <= r4) dx++;
    return r - dx;
}

void IRAM_ATTR gfx_fill_round_rect(uint16_t *fb, int x, int y, int w, int h, int r, uint16_t color) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) { gfx_fill_rect(fb, x, y, w, h, color); return; }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    x += s_off_x;
    y += s_off_y;

    for (int row = 0; row < h; row++) {
        int inset = rrect_inset(row, h, r);
        raw_hline(fb, x + inset, y + row, w - 2 * inset, color);
    }
}

void IRAM_ATTR gfx_fill_round_rect_blend(uint16_t *fb, int x, int y, int w, int h, int r, uint16_t color, uint8_t alpha) {
    if (w <= 0 || h <= 0 || alpha == 0) return;
    if (r <= 0) { gfx_fill_rect_blend(fb, x, y, w, h, color, alpha); return; }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    x += s_off_x;
    y += s_off_y;

    for (int row = 0; row < h; row++) {
        int inset = rrect_inset(row, h, r);
        raw_hline_blend(fb, x + inset, y + row, w - 2 * inset, color, alpha);
    }
}

void gfx_draw_round_rect(uint16_t *fb, int x, int y, int w, int h, int r, uint16_t color) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) { gfx_draw_rect(fb, x, y, w, h, color); return; }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    int x0 = x, y0 = y, x1 = x + w - 1, y1 = y + h - 1;
    /* Straight edges */
    gfx_hline(fb, x0 + r, y0, w - 2 * r, color);
    gfx_hline(fb, x0 + r, y1, w - 2 * r, color);
    gfx_vline(fb, x0, y0 + r, h - 2 * r, color);
    gfx_vline(fb, x1, y0 + r, h - 2 * r, color);

    /* Symmetric Bresenham quarter-circle corner arcs */
    int cx_l = x0 + r, cx_r = x1 - r;
    int cy_t = y0 + r, cy_b = y1 - r;
    int px = r, py = 0, err = 1 - px;
    while (px >= py) {
        gfx_pixel(fb, cx_l - px, cy_t - py, color);
        gfx_pixel(fb, cx_l - py, cy_t - px, color);
        gfx_pixel(fb, cx_r + px, cy_t - py, color);
        gfx_pixel(fb, cx_r + py, cy_t - px, color);
        gfx_pixel(fb, cx_l - px, cy_b + py, color);
        gfx_pixel(fb, cx_l - py, cy_b + px, color);
        gfx_pixel(fb, cx_r + px, cy_b + py, color);
        gfx_pixel(fb, cx_r + py, cy_b + px, color);
        py++;
        if (err < 0) {
            err += 2 * py + 1;
        } else {
            px--;
            err += 2 * (py - px + 1);
        }
    }
}

void gfx_fill_circle(uint16_t *fb, int cx, int cy, int r, uint16_t color) {
    if (r < 0) return;
    cx += s_off_x;
    cy += s_off_y;
    int r4 = 4 * r * r + 2 * r;
    for (int dy = -r; dy <= r; dy++) {
        int py = cy + dy;
        if ((unsigned)py >= SCREEN_H) continue;
        int d2y = 4 * dy * dy;
        int dx = 0;
        while (4 * (dx + 1) * (dx + 1) + d2y <= r4) dx++;
        raw_hline(fb, cx - dx, py, 2 * dx + 1, color);
    }
}

void gfx_fill_circle_blend(uint16_t *fb, int cx, int cy, int r, uint16_t color, uint8_t alpha) {
    if (r < 0 || alpha == 0) return;
    cx += s_off_x;
    cy += s_off_y;
    int r4 = 4 * r * r + 2 * r;
    for (int dy = -r; dy <= r; dy++) {
        int py = cy + dy;
        if ((unsigned)py >= SCREEN_H) continue;
        int d2y = 4 * dy * dy;
        int dx = 0;
        while (4 * (dx + 1) * (dx + 1) + d2y <= r4) dx++;
        raw_hline_blend(fb, cx - dx, py, 2 * dx + 1, color, alpha);
    }
}

void gfx_draw_circle(uint16_t *fb, int cx, int cy, int r, uint16_t color) {
    if (r < 0) return;
    int x = r, y = 0, err = 1 - x;
    while (x >= y) {
        gfx_pixel(fb, cx + x, cy + y, color);
        gfx_pixel(fb, cx + y, cy + x, color);
        gfx_pixel(fb, cx - y, cy + x, color);
        gfx_pixel(fb, cx - x, cy + y, color);
        gfx_pixel(fb, cx - x, cy - y, color);
        gfx_pixel(fb, cx - y, cy - x, color);
        gfx_pixel(fb, cx + y, cy - x, color);
        gfx_pixel(fb, cx + x, cy - y, color);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x + 1);
        }
    }
}

void gfx_draw_circle_blend(uint16_t *fb, int cx, int cy, int r, uint16_t color, uint8_t alpha) {
    if (r < 0 || alpha == 0) return;
    int x = r, y = 0, err = 1 - x;
    while (x >= y) {
        gfx_pixel_blend(fb, cx + x, cy + y, color, alpha);
        gfx_pixel_blend(fb, cx + y, cy + x, color, alpha);
        gfx_pixel_blend(fb, cx - y, cy + x, color, alpha);
        gfx_pixel_blend(fb, cx - x, cy + y, color, alpha);
        gfx_pixel_blend(fb, cx - x, cy - y, color, alpha);
        gfx_pixel_blend(fb, cx - y, cy - x, color, alpha);
        gfx_pixel_blend(fb, cx + y, cy - x, color, alpha);
        gfx_pixel_blend(fb, cx + x, cy - y, color, alpha);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x + 1);
        }
    }
}

void gfx_glow_disc(uint16_t *fb, int cx, int cy, int r, uint16_t color, uint8_t intensity) {
    if (r <= 0 || intensity == 0) return;
    cx += s_off_x;
    cy += s_off_y;
    int y0 = cy - r; if (y0 < 0) y0 = 0;
    int y1 = cy + r; if (y1 >= SCREEN_H) y1 = SCREEN_H - 1;
    int x0 = cx - r; if (x0 < 0) x0 = 0;
    int x1 = cx + r; if (x1 >= SCREEN_W) x1 = SCREEN_W - 1;
    int r2 = r * r;
    uint32_t recip_q16 = (255U << 16) / (uint32_t)r2;

    for (int py = y0; py <= y1; py++) {
        int dy = py - cy;
        int dy2 = dy * dy;
        uint16_t *row = fb + py * SCREEN_W;
        for (int px = x0; px <= x1; px++) {
            int dx = px - cx;
            int d2 = dx * dx + dy2;
            if (d2 < r2) {
                uint32_t w = ((uint32_t)(r2 - d2) * recip_q16) >> 16; /* 0..255 */
                uint32_t q = (w * w) >> 8; /* smooth quadratic falloff 0..254 */
                uint32_t k = (q * intensity) >> 8;
                if (k > 2) {
                    if (k > 255) k = 255;
                    row[px] = add565(row[px], dim565(color, (uint8_t)k));
                }
            }
        }
    }
}

void gfx_ring_glow(uint16_t *fb, int cx, int cy, int r, int thickness, uint16_t color, uint8_t intensity) {
    if (r <= 0 || thickness <= 0 || intensity == 0) return;
    cx += s_off_x;
    cy += s_off_y;
    int outer = r + thickness;
    int inner = r - thickness;
    if (inner < 0) inner = 0;
    int o2 = outer * outer;
    int i2 = inner * inner;
    int r2 = r * r;
    int band = (o2 - r2) > 0 ? (o2 - r2) : 1;

    int y0 = cy - outer; if (y0 < 0) y0 = 0;
    int y1 = cy + outer; if (y1 >= SCREEN_H) y1 = SCREEN_H - 1;
    int x0 = cx - outer; if (x0 < 0) x0 = 0;
    int x1 = cx + outer; if (x1 >= SCREEN_W) x1 = SCREEN_W - 1;

    for (int py = y0; py <= y1; py++) {
        int dy = py - cy;
        int dy2 = dy * dy;
        uint16_t *row = fb + py * SCREEN_W;
        for (int px = x0; px <= x1; px++) {
            int dx = px - cx;
            int d2 = dx * dx + dy2;
            if (d2 >= i2 && d2 <= o2) {
                int diff = d2 - r2;
                if (diff < 0) diff = -diff;
                int w = 255 - (diff * 255) / band;
                if (w > 0) {
                    uint8_t k = (uint8_t)(((uint32_t)w * intensity) >> 8);
                    row[px] = add565(row[px], dim565(color, k));
                }
            }
        }
    }
}

void gfx_line(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t color) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gfx_pixel(fb, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gfx_line_blend(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t color, uint8_t alpha) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gfx_pixel_blend(fb, x0, y0, color, alpha);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gfx_line_thick(uint16_t *fb, int x0, int y0, int x1, int y1, int thickness, uint16_t color) {
    if (thickness <= 1) { gfx_line(fb, x0, y0, x1, y1, color); return; }
    int r = thickness / 2;
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gfx_fill_circle(fb, x0, y0, r, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gfx_line_glow(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t core, uint16_t glow) {
    uint16_t halo = dim565(glow, 95);
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int ax = x0, ay = y0;
    for (;;) {
        gfx_pixel_add(fb, ax - 1, ay, halo);
        gfx_pixel_add(fb, ax + 1, ay, halo);
        gfx_pixel_add(fb, ax, ay - 1, halo);
        gfx_pixel_add(fb, ax, ay + 1, halo);
        if (ax == x1 && ay == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; ax += sx; }
        if (e2 <= dx) { err += dx; ay += sy; }
    }
    gfx_line(fb, x0, y0, x1, y1, core);
}

void gfx_fill_tri(uint16_t *fb, int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color) {
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; t = x0; x0 = x1; x1 = t; }
    if (y1 > y2) { int t = y1; y1 = y2; y2 = t; t = x1; x1 = x2; x2 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; t = x0; x0 = x1; x1 = t; }
    if (y0 == y2) return;

    int total_h = y2 - y0;
    for (int i = 0; i <= total_h; i++) {
        bool second_half = (i > y1 - y0) || (y1 == y0);
        int seg_h = second_half ? (y2 - y1) : (y1 - y0);
        if (seg_h == 0) seg_h = 1;
        int ax = x0 + ((x2 - x0) * i) / total_h;
        int bx = second_half
                 ? (x1 + ((x2 - x1) * (i - (y1 - y0))) / seg_h)
                 : (x0 + ((x1 - x0) * i) / seg_h);
        if (ax > bx) { int t = ax; ax = bx; bx = t; }
        gfx_hline(fb, ax, y0 + i, bx - ax + 1, color);
    }
}

void gfx_fill_quad(uint16_t *fb, int x0, int y0, int x1, int y1, int x2, int y2, int x3, int y3, uint16_t color) {
    gfx_fill_tri(fb, x0, y0, x1, y1, x2, y2, color);
    gfx_fill_tri(fb, x0, y0, x2, y2, x3, y3, color);
}

void gfx_blit_sprite(uint16_t *fb, int x, int y, int w, int h, const uint8_t *idx, const uint16_t *pal, int scale, bool flip_x) {
    if (scale < 1) scale = 1;
    for (int sy = 0; sy < h; sy++) {
        for (int sx = 0; sx < w; sx++) {
            int src_x = flip_x ? (w - 1 - sx) : sx;
            uint8_t cidx = idx[sy * w + src_x];
            if (cidx == 0) continue;
            uint16_t col = pal[cidx];
            if (scale == 1) {
                gfx_pixel(fb, x + sx, y + sy, col);
            } else {
                gfx_fill_rect(fb, x + sx * scale, y + sy * scale, scale, scale, col);
            }
        }
    }
}

int gfx_text_width(const char *s, int scale) {
    if (!s || !*s) return 0;
    if (scale < 1) scale = 1;
    int len = (int)strlen(s);
    return len * 6 * scale - scale;
}

static void draw_char(uint16_t *fb, int x, int y, char c, uint16_t color, int scale) {
    if (c < 32 || c > 126) c = '?';
    const uint8_t *cols = s_font5x7[(int)c - 32];
    for (int cx = 0; cx < 5; cx++) {
        uint8_t bits = cols[cx];
        if (!bits) continue;
        for (int cy = 0; cy < 7; cy++) {
            if (bits & (1U << cy)) {
                if (scale == 1) {
                    gfx_pixel(fb, x + cx, y + cy, color);
                } else {
                    gfx_fill_rect(fb, x + cx * scale, y + cy * scale, scale, scale, color);
                }
            }
        }
    }
}

void gfx_text(uint16_t *fb, int x, int y, const char *s, uint16_t color, int scale) {
    if (!s) return;
    if (scale < 1) scale = 1;
    int adv = 6 * scale;
    while (*s) {
        draw_char(fb, x, y, *s, color, scale);
        x += adv;
        s++;
    }
}

void gfx_text_shadow(uint16_t *fb, int x, int y, const char *s, uint16_t color, uint16_t shadow, int scale) {
    gfx_text(fb, x + scale, y + scale, s, shadow, scale);
    gfx_text(fb, x, y, s, color, scale);
}

void gfx_text_outline(uint16_t *fb, int x, int y, const char *s, uint16_t color, uint16_t outline, int scale) {
    gfx_text(fb, x - 1, y, s, outline, scale);
    gfx_text(fb, x + 1, y, s, outline, scale);
    gfx_text(fb, x, y - 1, s, outline, scale);
    gfx_text(fb, x, y + 1, s, outline, scale);
    gfx_text(fb, x, y, s, color, scale);
}

void gfx_text_center(uint16_t *fb, int cx, int y, const char *s, uint16_t color, int scale) {
    int w = gfx_text_width(s, scale);
    gfx_text(fb, cx - w / 2, y, s, color, scale);
}

void gfx_text_center_shadow(uint16_t *fb, int cx, int y, const char *s, uint16_t color, uint16_t shadow, int scale) {
    int w = gfx_text_width(s, scale);
    gfx_text_shadow(fb, cx - w / 2, y, s, color, shadow, scale);
}

/* Bold chunky 10x14 rounded arcade bitmap digits (2 bytes per row, bits 9..0 = left..right) */
static const uint16_t s_big_digits[10][14] = {
    {0x0FC,0x1FE,0x387,0x303,0x303,0x303,0x303,0x303,0x303,0x303,0x303,0x387,0x1FE,0x0FC}, /* 0 */
    {0x038,0x078,0x0F8,0x1F8,0x038,0x038,0x038,0x038,0x038,0x038,0x038,0x038,0x1FE,0x1FE}, /* 1 */
    {0x0FC,0x1FE,0x387,0x307,0x007,0x00E,0x01C,0x038,0x070,0x0E0,0x1C0,0x380,0x3FF,0x3FF}, /* 2 */
    {0x0FC,0x1FE,0x307,0x007,0x007,0x07E,0x07E,0x007,0x007,0x007,0x007,0x307,0x1FE,0x0FC}, /* 3 */
    {0x01C,0x03C,0x07C,0x0EC,0x1CC,0x38C,0x30C,0x3FF,0x3FF,0x00C,0x00C,0x00C,0x00C,0x00C}, /* 4 */
    {0x3FE,0x3FE,0x380,0x380,0x3FC,0x3FE,0x007,0x007,0x007,0x007,0x307,0x387,0x1FE,0x0FC}, /* 5 */
    {0x0FC,0x1FE,0x387,0x380,0x380,0x3FC,0x3FE,0x387,0x383,0x383,0x383,0x387,0x1FE,0x0FC}, /* 6 */
    {0x3FF,0x3FF,0x007,0x00E,0x01C,0x038,0x038,0x070,0x070,0x070,0x070,0x070,0x070,0x070}, /* 7 */
    {0x0FC,0x1FE,0x387,0x387,0x387,0x1FE,0x1FE,0x387,0x387,0x387,0x387,0x387,0x1FE,0x0FC}, /* 8 */
    {0x0FC,0x1FE,0x387,0x307,0x307,0x387,0x1FF,0x0FF,0x007,0x007,0x007,0x387,0x1FE,0x0FC}, /* 9 */
};

static void draw_big_digit(uint16_t *fb, int x, int y, int d, uint16_t fg, uint16_t glow) {
    const uint16_t *rows = s_big_digits[d % 10];
    uint16_t outline = rgb565(6, 10, 22);
    uint16_t halo = dim565(glow, 110);
    for (int ry = 0; ry < 14; ry++) {
        uint16_t m = rows[ry];
        for (int rx = 0; rx < 10; rx++) {
            if (m & (1U << (9 - rx))) {
                int px = x + rx;
                int py = y + ry;
                /* Soft 1px dark outline + neon halo behind non-core neighbors */
                for (int oy = -1; oy <= 1; oy++) {
                    for (int ox = -1; ox <= 1; ox++) {
                        if (ox == 0 && oy == 0) continue;
                        gfx_pixel_blend(fb, px + ox, py + oy, outline, 180);
                    }
                }
                gfx_pixel_add(fb, px - 2, py, halo);
                gfx_pixel_add(fb, px + 2, py, halo);
            }
        }
    }
    for (int ry = 0; ry < 14; ry++) {
        uint16_t m = rows[ry];
        for (int rx = 0; rx < 10; rx++) {
            if (m & (1U << (9 - rx))) {
                uint16_t c = (ry < 4) ? fg : lerp565(fg, glow, 55);
                gfx_pixel(fb, x + rx, y + ry, c);
            }
        }
    }
}

void gfx_big_number(uint16_t *fb, int cx, int y, uint32_t num, uint16_t fg, uint16_t glow) {
    char buf[12];
    snprintf(buf, sizeof(buf), "%lu", (unsigned long)num);
    int len = (int)strlen(buf);
    int total_w = len * 13 - 3;
    int x = cx - total_w / 2;
    for (int i = 0; i < len; i++) {
        draw_big_digit(fb, x + i * 13, y, buf[i] - '0', fg, glow);
    }
}

void gfx_draw_pill(uint16_t *fb, int x, int y, const char *text, uint16_t bg, uint16_t border, uint16_t fg) {
    int tw = gfx_text_width(text, 1);
    int pw = tw + 12;
    int ph = 13;
    gfx_fill_round_rect_blend(fb, x, y, pw, ph, 6, bg, 225);
    gfx_draw_round_rect(fb, x, y, pw, ph, 6, border);
    gfx_text(fb, x + 6, y + 3, text, fg, 1);
}

void gfx_draw_toast(uint16_t *fb, const char *text, uint16_t accent, uint8_t alpha) {
    if (!text || !*text || alpha == 0) return;
    int tw = gfx_text_width(text, 1);
    int pw = tw + 18;
    int ph = 15;
    int x = (SCREEN_W - pw) / 2;
    int y = 12;
    uint8_t bg_a = (uint8_t)(((uint16_t)alpha * 242U) >> 8);
    gfx_fill_round_rect_blend(fb, x + 1, y + 2, pw, ph, 7, rgb565(0, 0, 0), (uint8_t)(bg_a >> 1));
    gfx_fill_round_rect_blend(fb, x, y, pw, ph, 7, rgb565(10, 14, 24), bg_a);
    gfx_draw_round_rect(fb, x, y, pw, ph, 7, dim565(accent, alpha));
    gfx_text_center(fb, SCREEN_W / 2, y + 4, text, dim565(rgb565(248, 252, 255), alpha), 1);
}

void gfx_draw_hold_bar(uint16_t *fb, uint8_t progress, uint16_t color) {
    if (progress == 0) return;
    int bx = 70, by = 5, bw = 180, bh = 4;
    gfx_fill_round_rect_blend(fb, bx - 1, by - 1, bw + 2, bh + 2, 2, rgb565(8, 12, 20), 200);
    int fill_w = ((int)progress * bw) / 255;
    if (fill_w < 2) fill_w = 2;
    gfx_fill_round_rect(fb, bx, by, fill_w, bh, 2, color);
    gfx_pixel_add(fb, bx + fill_w - 1, by + 1, rgb565(255, 255, 255));
    gfx_pixel_add(fb, bx + fill_w - 1, by + 2, rgb565(255, 255, 255));
}

void gfx_draw_gameover_card(uint16_t *fb, const char *title, uint32_t score, uint32_t best,
                            bool is_new_best, uint16_t accent, uint32_t anim_ms) {
    int cx = SCREEN_W / 2;
    int cw = 216, ch = 124;
    int x = cx - cw / 2;
    int y = 24;

    /* Backdrop dim + frosted glass card */
    gfx_fill_rect_blend(fb, 0, 0, SCREEN_W, SCREEN_H, rgb565(4, 6, 14), 130);
    gfx_fill_round_rect_blend(fb, x + 3, y + 4, cw, ch, 12, rgb565(0, 0, 0), 160);
    gfx_fill_round_rect_blend(fb, x, y, cw, ch, 12, rgb565(16, 20, 36), 232);
    gfx_draw_round_rect(fb, x, y, cw, ch, 12, accent);
    gfx_draw_round_rect(fb, x + 1, y + 1, cw - 2, ch - 2, 11, dim565(accent, 90));

    gfx_text_center(fb, cx, y + 9, title ? title : "GAME OVER", accent, 1);
    gfx_text_center_shadow(fb, cx, y + 20, "GAME OVER", rgb565(255, 255, 255), rgb565(10, 12, 20), 2);

    /* Score readout */
    gfx_big_number(fb, cx, y + 43, score, rgb565(255, 255, 255), accent);

    /* Best / medal row */
    char buf[32];
    if (is_new_best) {
        uint8_t hue = (uint8_t)((anim_ms / 10U) & 0xFF);
        uint16_t shimmer = hsv565(hue, 210, 255);
        gfx_draw_pill(fb, cx - 72, y + 71, "NEW BEST!", rgb565(48, 28, 12), shimmer, shimmer);
    } else {
        snprintf(buf, sizeof(buf), "BEST %lu", (unsigned long)best);
        gfx_draw_pill(fb, cx - 72, y + 71, buf, rgb565(22, 28, 44), dim565(accent, 140), rgb565(210, 224, 248));
    }

    const char *medal = "ROOKIE";
    uint16_t mcol = rgb565(140, 160, 185);
    if (score >= 40) { medal = "PLATINUM"; mcol = rgb565(150, 245, 255); }
    else if (score >= 25) { medal = "GOLD"; mcol = rgb565(255, 210, 60); }
    else if (score >= 12) { medal = "SILVER"; mcol = rgb565(215, 225, 240); }
    else if (score >= 5)  { medal = "BRONZE"; mcol = rgb565(225, 140, 80); }
    gfx_draw_pill(fb, cx + 6, y + 71, medal, rgb565(20, 24, 38), mcol, mcol);

    /* Footer controls */
    gfx_hline_blend(fb, x + 16, y + 96, cw - 32, accent, 80);
    gfx_text_center(fb, cx, y + 104, "TAP: RETRY   HOLD: MENU", rgb565(190, 208, 232), 1);
}
