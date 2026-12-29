// For tests only, with AMP_FX_TWIN defined: the unit's own AMP plays each block on its own places, next to the pack's; the differences are counted and logged.
static struct { int in[128], out[128], voice[13]; int keep[128]; u32 blocks, bad, worst, first_bad, made, loud; int words[8]; int tries[4]; u32 seed, phase; int s_bad[4]; u32 values[4]; } twin __attribute__((used));
#define TE_IN ((int*)0x119025a0u)
static void twin_before(const Op1fEffectBlock* now) {
    if (now->fresh || !twin.made) {
        twin.made = 1;
        ((void (*)())0x8f018474u)();
        *(u32*)0x848cbaecu = 0xbf800000u;
        for (u32 i = 0; i < 0x124u / 4u; ++i) ((u32*)0x84c11a68u)[i] = 0;
        ((void (*)(void*))0x8d503e14u)((void*)0x84c11a68u);
        for (u32 i = 0; i < 4u; ++i) ((u32*)(0x84c11c48u + 28u * i))[0] = ((u32*)(0x84c11c48u + 28u * i))[1] = 0;
        ((void (*)(void*))0x8f0183e0u)(twin.voice);
    }
    if (twin.blocks % 40u == 0) for (int i = 0; i < 4; ++i) {
        twin.seed = twin.seed * 1664525u + 1013904223u; u32 r = twin.seed >> 13;
        u32 how = twin.blocks / 40u % 8u;
        twin.tries[i] = how == 0 ? now->values[i] : how == 1 ? 32767 : how == 2 ? 0 : (int)(r & 32767u);
    }
    u32 loud = twin.blocks / 300u % 4u;                 // full, loud, quiet, noise
    for (int i = 0; i < 64; ++i) {
        twin.phase += 0x01234567u; int a = (int)twin.phase, b = (int)(twin.phase * 3u);
        twin.seed = twin.seed * 1664525u + 1013904223u;
        now->left[i] = loud == 3 ? (int)twin.seed : a >> (loud * 4); now->right[i] = loud == 3 ? (int)(twin.seed * 69069u) >> 2 : b >> (1 + loud * 5);
    }
    for (int i = 0; i < 128; ++i) twin.keep[i] = TE_IN[i];
    for (int i = 0; i < 64; ++i) { TE_IN[2 * i] = now->left[i]; TE_IN[2 * i + 1] = now->right[i]; }
    for (int i = 0; i < 4; ++i) twin.words[i] = (int)((u32)twin.tries[i] << 16);
    ((void (*)(void*, int*, int*))0x8f017b48u)(twin.voice, twin.out, twin.words);
    for (int i = 0; i < 128; ++i) TE_IN[i] = twin.keep[i];
}
static void twin_after(const Op1fEffectBlock* now) {
    ++twin.blocks;
    u32 bad = 0;
    for (int i = 0; i < 64; ++i) for (int s = 0; s < 2; ++s) {
        int d = (s ? now->right : now->left)[i] - twin.out[2 * i + s]; u32 a = d < 0 ? -d : d;
        if (twin.out[2 * i + s] > (int)twin.loud) twin.loud = twin.out[2 * i + s];
        if (a) { bad = 1; if (a > twin.worst) twin.worst = a; }
    }
    if (bad && !twin.bad) { twin.first_bad = twin.blocks; for (int i = 0; i < 4; ++i) twin.values[i] = twin.tries[i]; }
    twin.bad += bad;
}
static void twin_say() {
    static u32 n; if (++n % 60u) return;
    op1f_log(1, "twin", 1, "twin: %u blocks, %u differ, worst %u, first %u at %u %u %u %u, loudest %08x", twin.blocks, twin.bad, twin.worst, twin.first_bad, twin.values[0], twin.values[1], twin.values[2], twin.values[3], twin.loud);
}
