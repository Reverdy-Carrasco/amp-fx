// amp fx: the unit's amp, its synth engine AMP, as an effect of the unit's lists, for a synth sound, a drum sound and the
// master.
//
// The sound. The engine is one firmware function (0x8f017b48) that works on the input's block and keeps what it remembers in
// fixed places of the firmware: one amp for the whole unit. So this pack goes through the same steps on memory of its own,
// which the base gives each place: the volume, the compressor, the drive between its two filters, and the tone. The
// compressor and the tone (the unit's EQ) are functions the firmware hands an object, and this pack hands them its own; the
// volume and the drive are the firmware's sums written again here. Both sides are played apart, the compressor listening to
// the louder one, as in the engine. Every function called on the audio thread is one the firmware calls there for the same
// work: they allocate nothing, wait for nothing, write no line and read nothing but their object, the block and constants.
//
// The values. vol, comp, tone and drive, 0 to 32767, the engine's own numbers, starting where a new AMP sound starts. The
// effect stands on the unit's `cwo`, whose four knobs go from 0 to 32767.
//
// The page is the engine's: the pack's picture is made on the unit from its own inputsynth.svg, without the icons of the
// input, with names on the parts that move and its words and figures in white, which the frame function colours.

#include "build_r6e_card.h"

typedef unsigned int u32;
typedef unsigned short u16;

enum { ASK = 0, KNOBS = 4, PLACES = 96, FRAMES = 64, FULL = 32767, BLOCK_LEVEL_8 = 44, FRAME_LEVEL_4 = 40 };
enum { VOL = 0, COMP = 1, TONE = 2, DRIVE = 3 };
static const int ONE = 0x7fffffff;                                // full scale, Q1.31

extern "C" const Op1fCard op1f_card_amp_fx OP1F_NAMED("op1f_card_amp_fx");

// ---------------------------------------------------------------- sums, as the firmware's

#define SUM(name, text) static inline int name(int a, int b) { int r; asm(text : "=d"(r) : "d"(a), "d"(b) : "cc"); return r; }
SUM(times, "%0 = %1 * %2 (T);")                                  // Q1.31 by Q1.31, cut
SUM(plus, "%0 = %1 + %2 (S);")                                   // held to full scale
SUM(minus, "%0 = %1 - %2 (S);")
template <int BY> static inline int up(int a) { int r; asm("%0 = %1 << %2 (S);" : "=d"(r) : "d"(a), "n"(BY) : "cc"); return r; }
static inline int size_of(int a) { int r; asm("%0 = ABS %1;" : "=d"(r) : "d"(a) : "cc"); return r; }

// The ROM's sums on floats, handed as their bits.
#define F_OF_INT ((u32 (*)(int))0x04021854u)
#define F_DIV ((u32 (*)(u32, u32))0x040219e4u)
#define F_MUL ((u32 (*)(u32, u32))0x04021ac0u)
#define F_SUB ((u32 (*)(u32, u32))0x040218e0u)
#define F_TO_INT ((int (*)(u32))0x04020fd8u)
#define F_TO_Q31 ((int (*)(u32))0x040212ccu)
enum { F_2_31 = 0x4f000000, F_9 = 0x41100000 };

// ---------------------------------------------------------------- the amp, on the audio thread

struct Compressor { int gain[64]; int set[4]; int follow[4]; int active; };            // the firmware's: 0x124 bytes
struct Eq { int inside[47]; };                                                         // the firmware's: 188 bytes
#define STOCK_COMP_MAKE ((void (*)(Compressor*))0x8d503e14u)
#define STOCK_COMP_SET ((void (*)(Compressor*, u32, u32, u32, u32))0x8d50408cu)
#define STOCK_COMP_HEAR ((void (*)(Compressor*, const int*))0x8d503e36u)               // the gains, from the block
#define STOCK_COMP_RUN ((void (*)(Compressor*, int*))0x8d503f38u)                      // and on it: 64 pairs, in place
#define STOCK_EQ_MAKE ((void (*)(Eq*))0x8d507030u)
#define STOCK_EQ_BAND ((void (*)(Eq*, int, int))0x8d506650u)                           // 0 high, 1 mid, 2 low
#define STOCK_EQ_RUN ((void (*)(Eq*, int*, int*))0x11a061e0u)                          // 64 frames, in place
static_assert(sizeof(Compressor) == 0x124 && sizeof(Eq) == 188, "the firmware's objects");

struct Glide { int now, step; };                                  // a level on its way
struct Amp {
    Compressor comp;
    Eq eq;
    Glide volume, push, dry, wet;
    int filter[2][4];                                             // a side's two filters, two words each
    int last[KNOBS];                                              // the values the levels below were made from
    int volume_to, push_to, dry_to, wet_to;
    int pairs[2 * FRAMES];                                        // the block, left and right in turn
};
static_assert(sizeof(Amp) <= 1280, "the recipe's state_bytes");

static volatile u32 shown_where, shown_how;                      // what `shown` was told last
static volatile int heard;                                       // the loudest sample of the last block at the place shown

// a / b of two Q1.31 fractions, held to full scale: the firmware's 64-bit division by a constant.
static int part_of(int a, int b) {
    if (a >= b) return ONE;
    u32 left = (u32)a, q = 0;
    for (u32 i = 0; i < 31u; ++i) {
        left <<= 1;
        q <<= 1;
        if (left >= (u32)b) { left -= (u32)b; q |= 1u; }
    }
    return (int)q;
}

// The firmware's knob curve (0x8f006130): `bend` 0x40000000 straight, above it hollow, under it round.
static int curve(int x, int bend) {
    if (bend <= 0x40000000) {
        x = minus(ONE, x);
        bend = minus(ONE, up<1>(bend));
        return minus(ONE, plus(times(x, minus(ONE, bend)), times(bend, times(x, x))));
    }
    bend = up<1>(plus(bend, (int)0xc0000000));
    return plus(times(x, minus(ONE, bend)), times(bend, times(x, x)));
}

static void volume_set(Amp* amp, int v) {
    const int KNEE = 0x6ccccccc, OVER = 0x13333333;              // 0.85 of the knob: the level as it is; the rest, up to twice
    int half = curve(part_of(v, KNEE), ONE) >> 1;
    int over = plus(v, (int)0x93333334);
    amp->volume_to = plus(half, times(half, part_of(over < 0 ? 0 : over, OVER)));
}

static void comp_set(Amp* amp, int v) {
    int low = (v * 200) >> 15, most = (v * 1000) >> 15, high = (v * 100) / 32768 - 80;
    if ((v * 100) % 32768 && high < 0) ++high;                   // cut towards 0, as the ROM does
    if (low > 160) low = 160;
    if (most > 192) most = 192;
    if (high < 0) high = 0;
    STOCK_COMP_SET(&amp->comp, (u32)low & 255u, (u32)most & 255u, (u32)(96 - 2 * high) & 255u, (u32)(-64 - 6 * high) & 255u);
}

static void drive_set(Amp* amp, int v) {
    static const int WET[10] = { ONE, 0x51eb851f, 0x40000000, 0x33333333, 0x2ccccccd,
                                 0x27ae147b, 0x26666666, 0x26666666, 0x26666666, 0x26666666 };
    int d = curve(v, 0x33333333);
    u32 at = F_MUL(F_DIV(F_OF_INT(d), F_2_31), F_9);
    int i = F_TO_INT(at), next = i < 9 ? i + 1 : i;
    int between = F_TO_Q31(F_SUB(at, F_OF_INT(i)));
    amp->push_to = plus(0x04000000, times(0x67ae147b, times(d, d)));
    amp->wet_to = plus(WET[i], times(between, minus(WET[next], WET[i])));
    int dry = minus(ONE, up<3>(d));
    amp->dry_to = dry < 0 ? 0 : dry;
}

// A level's step for this block: a 256th of the way for each sample; the first time, straight there.
static void glide(Glide* g, int to, u32 first) {
    if (first) { g->now = to; g->step = 0; }
    else g->step = minus(to, g->now) >> 8;
}

// One side of the drive for one frame. Filter A lifts the top, the fold bends what comes out of it, filter B puts the top
// back; `dry` of the sound goes round it all.
enum { A1 = (int)0xf043cfc0, A2 = 0x07d6b510, B0 = 0x08000000, B1 = (int)0xf0964760, B2 = 0x07856230 };

static inline int driven(int* f, int x, int push, int dry, int bent, int wet) {
    int y = plus(f[0], up<4>(times(x, B0)));
    f[0] = plus(f[1], up<4>(minus(times(x, B1), times(y, A1))));
    f[1] = up<4>(minus(times(x, B2), times(y, A2)));
    int u = up<5>(times(push, y));
    u = times(u, minus(ONE, size_of(u >> 1)));
    int z = plus(f[2], up<4>(times(u, B0)));
    f[2] = plus(f[3], up<4>(minus(times(u, A1), times(z, B1))));
    f[3] = up<4>(minus(times(u, A2), times(z, B2)));
    return plus(times(dry, x), times(wet, times(bent, z)));
}

static void amp_run(Amp* amp, int* left, int* right, const int* values, u32 fresh) {
    if (fresh) {
        u32* word = (u32*)amp;
        for (u32 i = 0; i < sizeof(Amp) / 4u; ++i) word[i] = 0;
        STOCK_COMP_MAKE(&amp->comp);
        STOCK_EQ_MAKE(&amp->eq);
    }
    int q[KNOBS];
    for (int i = 0; i < KNOBS; ++i) {
        q[i] = (int)((u32)values[i] << 16);
        if (!fresh && values[i] == amp->last[i]) continue;
        amp->last[i] = values[i];
        if (i == VOL) volume_set(amp, q[i]);
        else if (i == COMP) comp_set(amp, values[i]);
        else if (i == DRIVE) drive_set(amp, q[i]);
    }
    glide(&amp->volume, amp->volume_to, fresh);
    glide(&amp->push, amp->push_to, fresh);
    glide(&amp->dry, amp->dry_to, fresh);
    glide(&amp->wet, amp->wet_to, fresh);

    int* p = amp->pairs;
    int level = amp->volume.now, step = amp->volume.step;
    for (int i = 0; i < FRAMES; ++i) {
        level = plus(level, step);
        p[2 * i] = up<1>(times(left[i], level));
        level = plus(level, step);
        p[2 * i + 1] = up<1>(times(right[i], level));
    }
    amp->volume.now = level;

    STOCK_COMP_HEAR(&amp->comp, p);
    STOCK_COMP_RUN(&amp->comp, p);

    int f[2][4];
    for (int i = 0; i < 4; ++i) { f[0][i] = amp->filter[0][i]; f[1][i] = amp->filter[1][i]; }
    int push = amp->push.now, dry = amp->dry.now, wet = amp->wet.now;
    int push_by = amp->push.step, dry_by = amp->dry.step, wet_by = amp->wet.step;
    for (int i = 0; i < FRAMES; ++i) {
        push = plus(push, push_by);
        dry = plus(dry, dry_by);
        wet = plus(wet, wet_by);
        int bent = minus(ONE, dry);
        left[i] = driven(f[0], p[2 * i], push, dry, bent, wet);
        right[i] = driven(f[1], p[2 * i + 1], push, dry, bent, wet);
    }
    amp->push.now = push;
    amp->dry.now = dry;
    amp->wet.now = wet;
    for (int i = 0; i < 4; ++i) { amp->filter[0][i] = f[0][i]; amp->filter[1][i] = f[1][i]; }

    int mid = plus(minus(ONE, q[TONE]), (int)0xa6666666);        // the tone: the top as the knob, the bottom against it
    mid = minus(0x40000000, up<1>(mid < 0 ? 0 : mid));
    STOCK_EQ_BAND(&amp->eq, 2, minus(0x66666666, times(q[TONE], 0x4ccccccd)));
    STOCK_EQ_BAND(&amp->eq, 1, mid < 0 ? 0 : mid);
    STOCK_EQ_BAND(&amp->eq, 0, q[TONE]);
    STOCK_EQ_RUN(&amp->eq, left, right);
}

#ifdef AMP_FX_TWIN
#include "twin.h"
#endif

extern "C" void amp_fx_process(const Op1fEffectBlock* now) OP1F_NAMED("amp_fx_process");
extern "C" void amp_fx_process(const Op1fEffectBlock* now) {
    if (now->bytes < (u32)BLOCK_LEVEL_8 || now->state == 0 || now->frames != (u32)FRAMES) return;
#ifdef AMP_FX_TWIN
    twin_before(now);
#endif
#ifdef AMP_FX_TWIN
    amp_run((Amp*)now->state, now->left, now->right, twin.tries, now->fresh);
#else
    amp_run((Amp*)now->state, now->left, now->right, now->values, now->fresh);
#endif
#ifdef AMP_FX_TWIN
    twin_after(now);
#endif
    if (now->place != shown_where || shown_how == 0) return;
    int most = 0;
    for (int i = 0; i < FRAMES; ++i) {
        int l = size_of(now->left[i]), r = size_of(now->right[i]);
        if (l > most) most = l;
        if (r > most) most = r;
    }
    heard = most;
}

// ---------------------------------------------------------------- the page, on the display thread

extern "C" void amp_fx_shown(unsigned where, unsigned how) OP1F_NAMED("amp_fx_shown");
extern "C" void amp_fx_shown(unsigned where, unsigned how) {
    shown_where = where;
    shown_how = how;
}

// The knobs touched, told by the input function to the frame function; every event goes on to the firmware. A word is lit
// for a second after its knob was touched and fades in half a second more, as on the unit's own pages.
enum { KEY_CLICK = 54, LIT_FOR = 3072 };                          // LIT_FOR: 2048 a second, fading from 1024
static volatile u32 touches[KNOBS], touched_last;

extern "C" int amp_fx_input(const Op1fInput* e) OP1F_NAMED("amp_fx_input");
extern "C" int amp_fx_input(const Op1fInput* e) {
    if (!e->mine) return 0;
    u32 knob = e->what == (u32)OP1F_TURN ? e->key : e->what == (u32)OP1F_DOWN ? e->key - (u32)KEY_CLICK : (u32)KNOBS;
    if (knob < (u32)KNOBS) { touches[knob] = touches[knob] + 1u; touched_last = knob; }
    return 0;
}

#define SINES ((const int*)0x08011684u)                           // 1024 a turn, 1024 for 1
// The cable's swing: the firmware's own weight on a spring, moved by the unit's motion.
struct Swing { int spare[2]; int x, y; };                         // 1024ths of a pixel
#define STOCK_SWING ((Swing* (*)())0x8fc3d418u)
#define STOCK_SWING_PUSH ((void (*)(Swing*, const int*))0x8fc3d4eau)
#define STOCK_SWING_MOVE ((void (*)(Swing*, int))0x8fc3d8d0u)     // time, 1024 a second

enum { TURNS = 16, LAMPS = 3 };
static struct {
    void* document; void* knob[KNOBS]; void* wire[TURNS]; void* lamp[LAMPS]; void* card;
    u32 asked, up, where, ms, card_up, lit, figures, still;
    int angle[KNOBS], place[KNOBS];                               // place: a knob's value on its way, in 256ths
    int x, y, word[KNOBS], figure, lit_for[KNOBS];
    u32 seen[KNOBS];
} page;

static void* part(char letter, u32 i) {
    char name[4] = { letter, (char)(i < 10u ? '0' + i : '1'), (char)(i < 10u ? 0 : '0' + i - 10u), 0 };
    return op1f_node(page.document, name);
}

static void page_made() {
    if (page.asked) return;
    page.asked = 1;
    page.document = op1f_picture(&op1f_card_amp_fx, "amp_fx.svg");
    if (page.document == 0) return;
    for (u32 i = 0; i < (u32)KNOBS; ++i) { page.knob[i] = part('k', i); page.angle[i] = -1; }
    for (u32 i = 0; i < (u32)TURNS; ++i) page.wire[i] = part('w', i);
    for (u32 i = 0; i < (u32)LAMPS; ++i) { page.lamp[i] = part('v', i); if (page.lamp[i]) op1f_show(page.lamp[i], 0); }
    page.card = op1f_node(page.document, "offcard");
    if (page.card) op1f_show(page.card, 0);
    page.figures = ~0u;
    op1f_page_stand_in(&op1f_card_amp_fx, ASK, page.document);
}

static int held(int v, int low, int high) { return v < low ? low : v > high ? high : v; }

// A knob turned about its middle: 259 degrees from one end to the other.
static u32 turned(u32 i, int value) {
    static const int MIDDLE_X[KNOBS] = { 197120, 230400, 263680, 296960 };             // 1024ths of a pixel
    enum { MIDDLE_Y = 57856 };
    int angle = (((value >> 5) * 4628) >> 10) - 737;                                   // 1024 a radian
    if (page.knob[i] == 0 || page.angle[i] == angle) return 0;
    page.angle[i] = angle;
    int at = (angle * 163) >> 10, s = SINES[at & 1023], c = SINES[(at + 256) & 1023], x = MIDDLE_X[i], y = MIDDLE_Y;
    int m[9] = { c, s, 0, -s, c, 0, x - ((x * c - y * s) >> 10), y - ((x * s + y * c) >> 10), 1024 };
    op1f_move(page.knob[i], m);
    return 1;
}

static u32 swung(int ms) {
    Swing* swing = STOCK_SWING();
    STOCK_SWING_MOVE(swing, (ms * 1049) >> 10);
    if (swing->x == page.x && swing->y == page.y) return 0;
    page.x = swing->x;
    page.y = swing->y;
    for (int i = 0; i < TURNS; ++i) {
        int m[9] = { 1024, 0, 0, 0, 1024, 0, (page.x * i) >> 4, (page.y * i) >> 4, 1024 };
        if (page.wire[i]) op1f_move(page.wire[i], m);
    }
    return 1;
}

// The words and the figures: white in the picture, given their colour here.
enum { AREA_W = 160, AREA_H = 44 };
static u16 area[AREA_W * AREA_H];

static void coloured(void* canvas, int x, int y, int w, int h, const unsigned char* from, const unsigned char* to, int by) {
    u32 c[3];
    for (u32 i = 0; i < 3u; ++i) c[i] = (u32)(from[i] * (1024 - by) + to[i] * by) >> 10;
    if (op1f_paint_copy(canvas, x, y, w, h, area, w) == 0) return;
    for (int i = 0; i < w * h; ++i) {
        u32 light = (area[i] >> 5) & 63u;
        if (light) { light += light >> 5; area[i] = (u16)OP1F_COLOUR((c[0] * light) >> 6, (c[1] * light) >> 6, (c[2] * light) >> 6); }
    }
    op1f_paint_block(canvas, x, y, w, h, area, w, -1);
}

// The effect switched off: the unit darkens the page and lays its FX OFF card over it. The base leaves that to the pack.
// The card is a part of the pack's picture, made from the unit's own lfo_popup.svg; around it every pixel is halved and
// held to a dim 5 of 31, as the unit does.
enum { CARD_X = 107, CARD_Y = 74, CARD_RIGHT = 373, CARD_BOTTOM = 146, WIDE = 480, TALL = 224, DIM_ROWS = 8 };
static u16 dim[WIDE * DIM_ROWS];

static void darkened(void* canvas, int x, int y, int w, int h) {
    for (int top = y; top < y + h; top += DIM_ROWS) {
        int rows = y + h - top < DIM_ROWS ? y + h - top : DIM_ROWS;
        if (op1f_paint_copy(canvas, x, top, w, rows, dim, w) == 0) continue;
        for (int i = 0; i < w * rows; ++i) {
            u32 p = dim[i];
            if (p == 0) continue;
            u32 red = p >> 12, green = (p >> 7) & 15u, blue = (p >> 1) & 15u;
            dim[i] = (u16)(((red > 5u ? 5u : red) << 11) | ((green > 5u ? 5u : green) << 6) | (blue > 5u ? 5u : blue));
        }
        op1f_paint_block(canvas, x, top, w, rows, dim, w, -1);
    }
}

static void switched_off(void* canvas) {
    darkened(canvas, 0, 0, WIDE, CARD_Y);
    darkened(canvas, 0, CARD_Y, CARD_X, CARD_BOTTOM - CARD_Y);
    darkened(canvas, CARD_RIGHT, CARD_Y, WIDE - CARD_RIGHT, CARD_BOTTOM - CARD_Y);
    darkened(canvas, 0, CARD_BOTTOM, WIDE, TALL - CARD_BOTTOM);
}

extern "C" void amp_fx_frame(const Op1fFrame* now) OP1F_NAMED("amp_fx_frame");
extern "C" void amp_fx_frame(const Op1fFrame* now) {
    if (now->bytes < (u32)FRAME_LEVEL_4) return;
    page_made();
#ifdef AMP_FX_TWIN
    twin_say();
#endif
    u32 how = shown_how, where = shown_where;
    u32 up = (how & (u32)OP1F_SHOWN_UP) && where < (u32)PLACES;
    if (!up || page.document == 0) { page.up = 0; return; }
    int ms = (int)(now->ms - page.ms);
    page.ms = now->ms;
    u32 comes = !page.up || page.where != where, moved = comes;
    if (comes || ms < 0 || ms > 33) ms = 33;
    page.up = 1;
    page.where = where;

    int value[KNOBS];
    for (u32 i = 0; i < (u32)KNOBS; ++i) {
        value[i] = 0;
        op1f_param_heard(&op1f_card_amp_fx, ASK, where, i, &value[i]);                 // an LFO's move and all
        if (comes) page.place[i] = held(value[i] - 6554, 0, FULL) << 8;                // they turn up to their places
        int by = held((ms * 12582) >> 10, 0, 1024);                                    // 12 times the way a second
        int way = (value[i] << 8) - page.place[i];
        page.place[i] += (way >> 10) * by + (((way & 1023) * by) >> 10);
        moved |= turned(i, page.place[i] >> 8);
    }
    if (comes) {
        heard = 0;
        static const int PUSH[2] = { -51200, 102400 };
        STOCK_SWING_PUSH(STOCK_SWING(), PUSH);
    }
    moved |= swung(ms);

    u32 off = (how & (u32)OP1F_SHOWN_OFF) != 0;
    if (page.card && page.card_up != off) { page.card_up = off; op1f_show(page.card, (int)off); moved = 1; }

    // The lamps: on from -42.5, -29.7 and -12.7 dB.
    static const int LAMP_FROM[LAMPS] = { 0x00f70f0f, 0x0434e1f2, 0x1dcc2858 };
    for (u32 i = 0; i < (u32)LAMPS; ++i) {
        u32 lit = !off && heard >= LAMP_FROM[i];
        if (page.lamp[i] == 0 || ((page.lit >> i) & 1u) == lit) continue;
        page.lit ^= 1u << i;
        op1f_show(page.lamp[i], (int)lit);
        moved = 1;
    }

    for (u32 i = 0; i < (u32)KNOBS; ++i) {
        u32 t = touches[i];
        page.lit_for[i] = comes ? 0 : t != page.seen[i] ? (int)LIT_FOR : held(page.lit_for[i] - ((ms * 2097) >> 10), 0, LIT_FOR);
        page.seen[i] = t;
    }
    u32 last = touched_last;
    int figure = held(page.lit_for[last], 0, 1024);
    u32 figures = figure ? (u32)((value[last] * 99 + 16384) >> 15) : 100u;
    if (figures != page.figures) {
        char text[3] = { (char)('0' + figures / 10u), (char)('0' + figures % 10u), 0 };
        if (figures > 99u) text[0] = 0;
        if (op1f_text_set(page.document, "level", text, 0, OP1F_CENTRE)) page.figures = figures;
        moved = 1;
    }
    if (figure != page.figure) { page.figure = figure; moved = 1; }
    for (u32 i = 0; i < (u32)KNOBS; ++i) {
        int word = held(page.lit_for[i], 0, 1024);
        if (word != page.word[i]) { page.word[i] = word; moved = 1; }
    }

    if (now->page != &op1f_card_amp_fx || now->canvas == 0) { page.still = 0; return; }
    page.still = moved ? 0 : page.still + 1;
    if (page.still > 60) op1f_page_hold(&op1f_card_amp_fx, 0);    // at rest for a second: the picture kept while nothing moves
    if (op1f_frame_held(now)) return;
    static const unsigned char BLACK[3] = { 0, 0, 0 }, DARK[3] = { 0x37, 0x3d, 0x42 }, LIGHT[3] = { 0xa2, 0xa4, 0xa6 };
    static const short WORD_X[KNOBS + 1] = { 164, 195, 235, 272, 320 };
    for (int i = 0; i < KNOBS; ++i) coloured(now->canvas, WORD_X[i], 25, WORD_X[i + 1] - WORD_X[i], 13, DARK, LIGHT, page.word[i]);
    if (figure) coloured(now->canvas, 336, 124, 142, 42, BLACK, LIGHT, figure);
    if (off) switched_off(now->canvas);
}
