#include "pfxr.h"
static const int16_t sin_tab[1024] = {
#include "pfxr_sin.inc"
};
int pfxr_sin(int a) { return sin_tab[a & 1023]; }
int pfxr_cos(int a) { return sin_tab[(a + 256) & 1023]; }
