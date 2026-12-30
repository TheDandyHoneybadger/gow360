/* A program for the PlayStation 2's processor, to take the way of the game's: tools/recompile.py, then the console's build.
 * tests/whole_way.py compiles it for the PS2 and for this machine, and both have to compute the same. */
typedef unsigned int u32;
typedef int s32;
typedef unsigned char u8;
#define KEEP __attribute__((noinline, noclone, used))

#ifdef __mips__
/* As Metrowerks's compiler, which made most of the game, writes a switch: tests/program.S */
u32 mw_switch(u32 x, u32 y);
u32 mw_switch_from_3(u32 x, u32 y);
u32 mw_masked(u32 x);
u32 tail(u32 x);
u32 quad(const u32* from, u32* to);
#else
static u32 mw_switch(u32 x, u32 y) {
    static const u32 add[] = {100, 200, 300, 200, 400};
    return x < 5 ? y + add[x] : 7;
}
static u32 mw_switch_from_3(u32 x, u32 y) { return x - 3 < 4 ? y ^ (0x11u << (x - 3)) : 9; }
static u32 mw_masked(u32 x) { return (x & 3) * 5 + 1; }
static u32 hidden_c(u32 x) { return x * 3 + 1; }
static u32 tail(u32 x) { return hidden_c(x + 1); }
static u32 quad(const u32* from, u32* to) {
    u32 k, sum = 0;
    for (k = 0; k < 4; ++k) to[k] = from[k] + 1, sum += to[k];
    return sum;
}
#endif

KEEP static u32 gcc_switch(u32 x, u32 y) {
    switch (x) {
    case 0: return y + 1;
    case 1: return y * 3;
    case 2: return y ^ 0x55;
    case 3: return y >> 3;
    case 4: return y - x;
    case 5: return y << 2;
    case 6: return ~y;
    case 9: return y / 7;
    default: return 0xBAD;
    }
}

typedef u32 (*Step)(u32);
KEEP static u32 twice(u32 x) { return x * 2; }
KEEP static u32 third(u32 x) { return x / 3; }
KEEP static u32 turned(u32 x) { return x << 7 | x >> 25; }
static Step const steps[] = {twice, third, turned, tail};

KEEP static float curve(float x, float y) { return (x * y + 0.5f) / (y - 2.25f) - x; }
KEEP static s32 rounded(float x) { return (s32)(x * 16.0f); }

static u8 bytes[64] __attribute__((aligned(16)));
static u32 from[4] __attribute__((aligned(16))) = {1, 0xFFFFFFFF, 0x7FFFFFFF, 40}, to[4] __attribute__((aligned(16)));
u32 results[64];

KEEP u32 test_main(void) {
    u32 n = 0, k, h = 2166136261u;
    for (k = 0; k < 11; ++k) h = h * 31 + gcc_switch(k, h);
    results[n++] = h;
    for (k = 0; k < 7; ++k) results[n++] = mw_switch(k, k * 1000);
    for (k = 0; k < 9; ++k) results[n++] = mw_switch_from_3(k, k * 1000);
    for (k = 0; k < 6; ++k) results[n++] = mw_masked(k);
    for (k = 0; k < 12; ++k) h = steps[k & 3](h) + k;
    results[n++] = h;
    for (k = 0; k < 8; ++k) results[n++] = (u32)rounded(curve((float)k * 0.75f, (float)(s32)(k - 4)));
    for (k = 0; k < 64; ++k) bytes[k] = (u8)(k * 37 + (bytes[(k + 63) & 63] >> 1));
    for (k = 0, h = 0; k < 64; ++k) h = h * 131 + bytes[k];
    results[n++] = h;
    results[n++] = (u32)((unsigned long long)h * 0x9E3779B9u >> 32);
    results[n++] = quad(from, to);
    return n;
}
