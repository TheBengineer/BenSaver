/*
 * scene_life.c - genetic life on a pixel grid. The ground holds red, green and blue material
 * in every pixel. Organisms (at most one per pixel) take material in, convert some of it into
 * energy, and release the rest as waste into the ground. Organisms with enough energy divide,
 * and the child's genome is a mutated copy. The side panel lists the populations.
 * Plan and details: docs/scenes/genetic-life.md
 */
#include "scene.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GW          192
#define GH          108
#define NCELLS      (GW * GH)
#define TICK_SECS   0.05f          /* 20 ticks per second */
#define MAX_TICKS   10             /* per frame, so a slow frame cannot stall the scene */
#define DIFFUSE     0.15f
#define DECAY       0.002f         /* fraction of the ground lost per tick */
#define UPKEEP      0.2f           /* energy an organism loses per tick */
#define CHILD_ENERGY 4.0f          /* energy a newborn starts with; the parent pays the same */
#define SOURCE_EDGE 3.0f           /* green on the top row, blue on the bottom row, per tick */
#define VENT_RED    30.0f          /* red added per tick at each vent (was 6: vents are strong sources now) */
#define NVENTS      40             /* red vents: stepping stones across the void (was 24) */
#define SEED_EVERY  20             /* ticks between random newcomers */
#define SEED_FRACTION 0.05f        /* newcomers only while the grid is this empty */
#define DISPERSE_R  3              /* a child lands on an empty cell within this many cells of its parent */
#define DISPERSE_TRIES 12          /* random tries for an empty landing cell */
#define MATE_R      3              /* a mate must be within this many cells */
#define MATE_TOL    0.3f           /* genomes must differ by less than this (0 identical, 1 far apart) */
#define DEATH_CHANCE 0.005f        /* per organism per tick: a random death, so space frees up */
#define MIN_SHOWN   5              /* species with fewer members are not listed */
#define MAX_SPECIES 1024
#define PANEL_FRAC  0.22f
#define SEL_SECOND  0.4f           /* the second colour is consumed only if its selector is at least this */
#define INTAKE      0.2f           /* fraction of the ground's colour drawn into the bag each tick, for eaten colours */
#define TM_MAX      12             /* species in the treemap; the rest of the organisms is one more tile */
#define WARMUP_TICKS 300
#define START_FRACTION 0.01f      /* sparse random start, placed after the terrain warm-up */
#define TERRAIN_MAX 120.0f         /* the starting terrain: noise scaled to 0..this per channel */
#define TERRAIN_CELLS 5.0f         /* noise features across the grid width */
#define SCENE_SECS  600.0f

static const float ENERGY_OF[3] = { 1.0f, 2.0f, 3.0f };   /* energy content per unit: R, G, B */

/* The genome is five channels. Need and waste are derived from them (see derive). */
typedef struct {
    float sel[3];             /* selectors R, G, B: 0..1. The top two are consumed */
    float amt[2];             /* amounts 0.5..5: the first sets the highest need, the second the lowest */
    float eff;                /* efficiency 0.8..1.2 */
    float pass;               /* pass-through -1..0.6; below 0 nothing passes through */
    float divide_at;          /* 10..40 energy needed to divide */
    float need[3];            /* derived: units of each colour consumed per conversion */
    float waste[3];           /* derived: units of each colour released per conversion */
} Genome;

typedef struct {
    Genome g;
    float bag[3];              /* colour the organism carries */
    float energy;
    int alive;
    unsigned int born;         /* tick it was born in; newborns sit out their first tick */
    unsigned int pop;          /* population id: a mutation starts a new one; a plain copy keeps the parent's */
} Org;

typedef struct { unsigned int key; int count; Genome rep; } Species;

static float g_ground[NCELLS][3], g_scratch[NCELLS][3];
static Org g_org[NCELLS];
static int g_norg;
static unsigned int g_tick;
static float g_tick_acc;
static float g_species_timer;
static int g_order[NCELLS];
static int g_vents[NVENTS];
static Color g_pix[NCELLS];
static Texture2D g_tex;
static int g_tex_loaded;
static Species g_species[MAX_SPECIES];
static int g_nspecies;
static unsigned int g_next_pop = 1;   /* next population id to hand out */


static float frand(float a, float b) { return a + (b - a) * ((float)rand() / (float)RAND_MAX); }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
#define AMT_MIN   0.5f
#define AMT_MAX   5.0f
#define EFF_MIN   0.8f
#define EFF_MAX   1.2f
#define PASS_MIN  -1.0f
#define PASS_MAX  0.6f
static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* Derive need and waste from the channels.
   - The top two selectors are consumed (the second only if at least SEL_SECOND). The first
     amount goes to the top selector and gives the highest need; the second goes to the
     second selector and gives the lowest. With one colour, that colour takes the highest amount.
   - Energy is conserved. Pass-through goes out in the colours eaten; the rest is released in the
     colours not eaten, split equally by energy. Efficiency multiplies the energy output. */
static void derive(Genome *g) {
    int o[3] = { 0, 1, 2 };
    for (int i = 0; i < 3; i++)
        for (int k = i + 1; k < 3; k++)
            if (g->sel[o[k]] > g->sel[o[i]]) { int t = o[i]; o[i] = o[k]; o[k] = t; }
    float hi = fmaxf(g->amt[0], g->amt[1]), lo = fminf(g->amt[0], g->amt[1]);
    for (int c = 0; c < 3; c++) g->need[c] = 0;
    g->need[o[0]] = hi;
    if (g->sel[o[1]] >= SEL_SECOND) g->need[o[1]] = lo;
    /* Energy is conserved, not matter. The energy of the input is E = sum(need * content).
       Pass-through (p x E) goes out in the colours eaten, as units of those colours.
       The rest, eff x (1 - p) x E, is released in the colours not eaten, split equally by energy
       between them and converted to units (energy / content). */
    float p = clampf(g->pass, 0.0f, PASS_MAX);
    float e_in = 0;
    int eaten = 0;
    for (int c = 0; c < 3; c++) {
        e_in += g->need[c] * ENERGY_OF[c];
        if (g->need[c] > 0) eaten++;
    }
    float rest = (1.0f - p) * g->eff * e_in;
    for (int c = 0; c < 3; c++) {
        if (g->need[c] > 0) g->waste[c] = g->need[c] * p;
        else g->waste[c] = (rest / (3 - eaten)) / ENERGY_OF[c];
    }
}

/* Energy gained by one conversion: the energy of what is eaten minus the energy of what is
   released. Efficiency scales the energy output, so the gain is (1 - pass) x (1 - eff) x input;
   it is positive only when eff < 1, so energy cannot be made from nothing. */
static float gain_of(const Genome *g) {
    float in = 0, out = 0;
    for (int c = 0; c < 3; c++) {
        in  += g->need[c]  * ENERGY_OF[c];
        out += g->waste[c] * ENERGY_OF[c];
    }
    return in - out;
}

static int genome_viable(const Genome *g) {
    float total = g->need[0] + g->need[1] + g->need[2];
    return total >= 1.0f && gain_of(g) > 0;
}

static Genome random_genome(void) {
    for (;;) {
        Genome g;
        for (int c = 0; c < 3; c++) g.sel[c] = frand(0.0f, 1.0f);
        g.amt[0] = frand(AMT_MIN, AMT_MAX);
        g.amt[1] = frand(AMT_MIN, AMT_MAX);
        g.eff = frand(EFF_MIN, EFF_MAX);
        g.pass = frand(PASS_MIN, PASS_MAX);
        g.divide_at = frand(12.0f, 20.0f);
        derive(&g);
        if (genome_viable(&g)) return g;
    }
}

/* Each channel changes by a small random amount with probability 0.03. A change that breaks
   viability is undone. Returns whether the genome changed. */
static int mutate(Genome *g) {
    Genome old = *g;
    for (int c = 0; c < 3; c++)
        if (frand(0, 1) < 0.03f) g->sel[c] = clampf(g->sel[c] + frand(-0.1f, 0.1f), 0.0f, 1.0f);
    for (int k = 0; k < 2; k++)
        if (frand(0, 1) < 0.03f) g->amt[k] = clampf(g->amt[k] + frand(-0.25f, 0.25f), AMT_MIN, AMT_MAX);
    if (frand(0, 1) < 0.03f) g->eff = clampf(g->eff + frand(-0.03f, 0.03f), EFF_MIN, EFF_MAX);
    if (frand(0, 1) < 0.03f) g->pass = clampf(g->pass + frand(-0.1f, 0.1f), PASS_MIN, PASS_MAX);
    derive(g);
    if (!genome_viable(g)) *g = old;
    if (frand(0, 1) < 0.03f) g->divide_at = clampf(g->divide_at + frand(-1.0f, 1.0f), 10.0f, 40.0f);
    return memcmp(&old, g, sizeof old) != 0;
}

/* Colour of a species: what it eats. Pure red eaters are red, mixed eaters are mixed. */
static Color genome_colour(const Genome *g, unsigned char alpha) {
    int r = 60 + (int)(g->need[0] * 48), gr = 60 + (int)(g->need[1] * 48), b = 60 + (int)(g->need[2] * 48);
    return (Color){ (unsigned char)clampi(r, 0, 255), (unsigned char)clampi(gr, 0, 255),
                    (unsigned char)clampi(b, 0, 255), alpha };
}

static void place(int c, const Genome *g, unsigned int pop) {
    memset(&g_org[c], 0, sizeof g_org[c]);
    g_org[c].g = *g;
    g_org[c].pop = pop;
    g_org[c].energy = CHILD_ENERGY;
    g_org[c].alive = 1;
    g_org[c].born = g_tick;
    g_norg++;
}

/* Value noise with smooth interpolation, summed over octaves (fractal). Used for the terrain. */
static unsigned int hash2(int x, int y, unsigned int s) {
    unsigned int h = s * 0x9E3779B9u ^ (unsigned int)x * 0x85EBCA6Bu ^ (unsigned int)y * 0xC2B2AE35u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
static float lattice(int x, int y, unsigned int s) { return (float)(hash2(x, y, s) & 0xFFFFFFu) / 16777215.0f; }
static float value_noise(float x, float y, unsigned int s) {
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    float a = lattice(xi, yi, s),     b = lattice(xi + 1, yi, s);
    float c = lattice(xi, yi + 1, s), d = lattice(xi + 1, yi + 1, s);
    float top = a + (b - a) * fx, bot = c + (d - c) * fx;
    return top + (bot - top) * fy;
}
static float fbm(float x, float y, unsigned int s) {
    float sum = 0, amp = 0.5f, norm = 0;
    for (int oct = 0; oct < 4; oct++) {
        sum += amp * value_noise(x, y, s + oct);
        norm += amp;
        x *= 2.0f; y *= 2.0f; amp *= 0.5f;
    }
    return sum / norm;
}

/* How different two genomes are: the mean of the normalised channel differences, 0 (the same)
   to 1. Mates must be within MATE_TOL of each other. */
static float genome_dist(const Genome *a, const Genome *b) {
    float d = 0;
    for (int c = 0; c < 3; c++) d += fabsf(a->sel[c] - b->sel[c]);
    for (int k = 0; k < 2; k++) d += fabsf(a->amt[k] - b->amt[k]) / (AMT_MAX - AMT_MIN);
    d += fabsf(a->eff - b->eff) / (EFF_MAX - EFF_MIN);
    d += fabsf(a->pass - b->pass) / (PASS_MAX - PASS_MIN);
    return d / 7.0f;
}

/* Crossover: each channel comes from one parent at random. */
static Genome cross(const Genome *a, const Genome *b) {
    Genome c = *a;
    for (int i = 0; i < 3; i++) if (rand() & 1) c.sel[i] = b->sel[i];
    for (int k = 0; k < 2; k++) if (rand() & 1) c.amt[k] = b->amt[k];
    if (rand() & 1) c.eff = b->eff;
    if (rand() & 1) c.pass = b->pass;
    if (rand() & 1) c.divide_at = b->divide_at;
    derive(&c);
    return c;
}

static void world_tick(void) {
    g_tick++;

    /* sources: green along the top edge, blue along the bottom, red from the vents */
    for (int x = 0; x < GW; x++) {
        g_ground[x][1] += SOURCE_EDGE;
        g_ground[(GH - 1) * GW + x][2] += SOURCE_EDGE;
    }
    for (int v = 0; v < NVENTS; v++) g_ground[g_vents[v]][0] += VENT_RED;

    /* random order, so no organism always acts first */
    for (int i = NCELLS - 1; i > 0; i--) {
        int j = rand() % (i + 1);
        int t = g_order[i]; g_order[i] = g_order[j]; g_order[j] = t;
    }

    /* metabolism: intake, convert, upkeep. Starvation kills here. */
    for (int k = 0; k < NCELLS; k++) {
        int c = g_order[k];
        Org *o = &g_org[c];
        if (!o->alive || o->born == g_tick) continue;

        for (int ch = 0; ch < 3; ch++) {
            if (o->g.need[ch] <= 0) continue;          /* only the colours it eats */
            float cap = 3.0f * o->g.need[ch] + 0.5f;
            float room = cap - o->bag[ch];
            float take = g_ground[c][ch] * INTAKE;
            if (take > room) take = room;
            if (take < 0) take = 0;
            g_ground[c][ch] -= take;
            o->bag[ch] += take;
        }

        int can = genome_viable(&o->g);
        for (int ch = 0; ch < 3 && can; ch++)
            if (o->bag[ch] < o->g.need[ch]) can = 0;
        if (can) {
            for (int ch = 0; ch < 3; ch++) {
                o->bag[ch] -= o->g.need[ch];
                g_ground[c][ch] = fminf(255.0f, g_ground[c][ch] + o->g.waste[ch]);
            }
            o->energy += gain_of(&o->g);
        }

        o->energy -= UPKEEP;
        if (o->energy <= 0) {
            for (int ch = 0; ch < 3; ch++) g_ground[c][ch] = fminf(255.0f, g_ground[c][ch] + o->bag[ch]);
            o->alive = 0;
            g_norg--;
        }
    }

    /* random death: a bacterium can die for no reason, which keeps the ground turning over */
    for (int c = 0; c < NCELLS; c++) {
        if (!g_org[c].alive || g_org[c].born == g_tick) continue;
        if (frand(0, 1) >= DEATH_CHANCE) continue;
        for (int ch = 0; ch < 3; ch++) g_ground[c][ch] = fminf(255.0f, g_ground[c][ch] + g_org[c].bag[ch]);
        g_org[c].alive = 0;
        g_norg--;
    }

    /* reproduction: an organism with the energy to divide looks for a mate within MATE_R whose
       genome is similar (within MATE_TOL) and also ready. With a mate, the child is a crossover
       of the two and each parent pays half CHILD_ENERGY. Without one, the organism copies itself
       and pays the full CHILD_ENERGY. The child is mutated and lands on an empty cell within
       DISPERSE_R of the parent. */
    for (int k = 0; k < NCELLS; k++) {
        int c = g_order[k];
        Org *o = &g_org[c];
        if (!o->alive || o->born == g_tick || o->energy < o->g.divide_at) continue;
        int x = c % GW, y = c / GW;
        int mate = -1, seen = 0;
        for (int dy = -MATE_R; dy <= MATE_R; dy++)
            for (int dx = -MATE_R; dx <= MATE_R; dx++) {
                if (!dx && !dy) continue;
                int nx = x + dx, ny = y + dy;
                if (nx < 0 || nx >= GW || ny < 0 || ny >= GH) continue;
                int m = ny * GW + nx;
                Org *p = &g_org[m];
                if (!p->alive || p->born == g_tick || p->energy < p->g.divide_at) continue;
                if (genome_dist(&o->g, &p->g) > MATE_TOL) continue;
                seen++;
                if (rand() % seen == 0) mate = m;      /* reservoir sample: pick one at random */
            }
        /* with a similar mate nearby, the child is a crossover and each parent pays half;
           alone, the organism copies itself and pays the full cost */
        Org *p = mate >= 0 ? &g_org[mate] : NULL;
        Genome child = p ? cross(&o->g, &p->g) : o->g;
        if (!genome_viable(&child)) continue;
        unsigned int pop = o->pop;
        if (mutate(&child)) pop = g_next_pop++;     /* a mutation starts a new population */
        float cost = p ? 0.5f * CHILD_ENERGY : CHILD_ENERGY;
        for (int t = 0; t < DISPERSE_TRIES; t++) {
            int nx = x + (int)(rand() % (2 * DISPERSE_R + 1)) - DISPERSE_R;
            int ny = y + (int)(rand() % (2 * DISPERSE_R + 1)) - DISPERSE_R;
            if (nx < 0 || nx >= GW || ny < 0 || ny >= GH) continue;
            int m = ny * GW + nx;
            if (g_org[m].alive) continue;
            o->energy -= cost;
            if (p) p->energy -= cost;
            place(m, &child, pop);
            break;
        }
    }

    /* diffusion and decay of the ground; the grid edge reflects (no neighbour there) */
    for (int c = 0; c < NCELLS; c++) {
        int x = c % GW, y = c / GW;
        int nb4[4] = { y > 0 ? c - GW : c, y < GH - 1 ? c + GW : c,
                       x > 0 ? c - 1 : c, x < GW - 1 ? c + 1 : c };
        for (int ch = 0; ch < 3; ch++) {
            float here = g_ground[c][ch];
            float sum = 0;
            for (int d = 0; d < 4; d++) sum += g_ground[nb4[d]][ch];
            float v = here + DIFFUSE * (sum - 4.0f * here);
            g_scratch[c][ch] = clampf(v * (1.0f - DECAY), 0.0f, 255.0f);
        }
    }
    memcpy(g_ground, g_scratch, sizeof g_ground);

    /* newcomers, so a dying world can recover; only while it is mostly empty */
    if (g_tick % SEED_EVERY == 0 && g_norg < SEED_FRACTION * NCELLS) {
        for (int tries = 0; tries < 50; tries++) {
            int c = rand() % NCELLS;
            if (!g_org[c].alive) { Genome g = random_genome(); place(c, &g, g_next_pop++); break; }
        }
    }
}

static void update_species(void) {
    g_nspecies = 0;
    for (int c = 0; c < NCELLS; c++) {
        if (!g_org[c].alive) continue;
        unsigned int key = g_org[c].pop;
        int found = -1;
        for (int s = 0; s < g_nspecies; s++)
            if (g_species[s].key == key) { found = s; break; }
        if (found < 0 && g_nspecies < MAX_SPECIES) {
            found = g_nspecies++;
            g_species[found].key = key;
            g_species[found].count = 0;
            g_species[found].rep = g_org[c].g;
        }
        if (found >= 0) g_species[found].count++;
    }
    /* largest first (selection sort; the list is short) */
    for (int i = 0; i < g_nspecies; i++)
        for (int j = i + 1; j < g_nspecies; j++)
            if (g_species[j].count > g_species[i].count) {
                Species t = g_species[i]; g_species[i] = g_species[j]; g_species[j] = t;
            }
}

/* ---- scene interface ---- */

static void life_init(unsigned int seed) {
    (void)seed;
    /* starting terrain: each channel is fractal value noise, so the ground starts as hills and
       valleys of red, green and blue rather than static. Warm-up diffuses it a little. */
    for (int ch = 0; ch < 3; ch++) {
        unsigned int s = (unsigned int)rand();
        float f = TERRAIN_CELLS / GW;
        for (int y = 0; y < GH; y++)
            for (int x = 0; x < GW; x++) {
                float v = fbm(x * f, y * f, s);
                v = clampf((v - 0.25f) / 0.5f, 0.0f, 1.0f);   /* stretch the middle of the range */
                g_ground[y * GW + x][ch] = TERRAIN_MAX * v * v;
            }
    }
    memset(g_org, 0, sizeof g_org);
    g_norg = 0;
    g_tick = 0;
    g_tick_acc = 0;
    g_species_timer = 0;
    for (int i = 0; i < NCELLS; i++) g_order[i] = i;
    for (int v = 0; v < NVENTS; v++) g_vents[v] = rand() % NCELLS;
    /* warm up the ground alone, so the terrain and sources settle before any organism exists */
    for (int t = 0; t < WARMUP_TICKS; t++) world_tick();
    for (int c = 0; c < NCELLS; c++) {
        if (frand(0, 1) < START_FRACTION) { Genome g = random_genome(); place(c, &g, g_next_pop++); }
    }
    update_species();
    if (!g_tex_loaded) {
        Image img = GenImageColor(GW, GH, BLACK);
        g_tex = LoadTextureFromImage(img);
        UnloadImage(img);
        SetTextureFilter(g_tex, TEXTURE_FILTER_POINT);   /* crisp pixels */
        g_tex_loaded = 1;
    }
}

static void life_update(float dt) {
    g_tick_acc += dt;
    int n = 0;
    while (g_tick_acc >= TICK_SECS && n < MAX_TICKS) {
        world_tick();
        g_tick_acc -= TICK_SECS;
        n++;
    }
    if (g_tick_acc > TICK_SECS) g_tick_acc = TICK_SECS;
    g_species_timer += dt;
    if (g_species_timer >= 1.0f) { update_species(); g_species_timer = 0; }
}

/* An amount as text: a whole number, or one decimal place. */
static int fmt_amt(char *out, size_t n, float v) {
    if (fabsf(v - roundf(v)) < 0.05f) return snprintf(out, n, "%d", (int)roundf(v));
    return snprintf(out, n, "%.1f", v);
}

static void format_recipe(const Genome *g, char *out, size_t n) {
    const char letters[3] = { 'R', 'G', 'B' };
    int pos = 0;
    out[0] = 0;
    for (int c = 0; c < 3; c++)
        if (g->need[c] > 0.05f) {
            char a[16];
            fmt_amt(a, sizeof a, g->need[c]);
            pos += snprintf(out + pos, n - pos, "%s%s%c", pos ? " " : "", a, letters[c]);
        }
    if (!pos) pos += snprintf(out + pos, n - pos, "nothing");
    pos += snprintf(out + pos, n - pos, "  ->");
    for (int c = 0; c < 3; c++)
        if (g->waste[c] > 0.05f) {
            char a[16];
            fmt_amt(a, sizeof a, g->waste[c]);
            pos += snprintf(out + pos, n - pos, " %s%c", a, letters[c]);
        }
    if (!(g->waste[0] > 0.05f || g->waste[1] > 0.05f || g->waste[2] > 0.05f))
        snprintf(out + pos, n - pos, " none");
}

static Color element_colour(int ch) {
    static const Color c[3] = { { 230, 70, 70, 255 }, { 70, 220, 90, 255 }, { 80, 120, 240, 255 } };
    return c[ch];
}

/* Conversion icon, as in "3 blue and 2 red make 4 green": a box for the need side, an arrow,
   and a box for the waste side. Each box is as tall as the row, and its width is proportional
   to the units in it (one fixed width per unit, so every icon uses the same scale). Each colour
   is a strip inside the box, in proportion to its amount, with its count written in the strip
   when it fits. Drawn only when the whole icon fits in avail; returns whether it did. */
static void draw_strips(const float *amt, float x, float y, float h, float unit, float fs) {
    float cx = x;
    for (int c = 0; c < 3; c++) {
        if (amt[c] <= 0.05f) continue;
        float w = amt[c] * unit;
        DrawRectangle((int)cx, (int)y, (int)w, (int)h, element_colour(c));
        char n[16];
        fmt_amt(n, sizeof n, amt[c]);
        int tw = MeasureText(n, (int)(fs * 0.7f));
        if (tw + 2 <= w)
            DrawText(n, (int)(cx + (w - tw) * 0.5f), (int)(y + h * 0.15f), (int)(fs * 0.7f), (Color){ 10, 14, 20, 255 });
        cx += w;
    }
}

/* The five channels of a genome as small bars, each scaled 0 to 1 over its range:
   selector R, G, B (element colours), amount 1, amount 2 (white), efficiency (cyan) and
   pass-through (yellow). A bar is drawn from the bottom of a dark slot. */
static float draw_channel_bars(const Genome *g, float x, float y, float h) {
    float vals[7] = {
        g->sel[0], g->sel[1], g->sel[2],
        (g->amt[0] - AMT_MIN) / (AMT_MAX - AMT_MIN),
        (g->amt[1] - AMT_MIN) / (AMT_MAX - AMT_MIN),
        (g->eff - EFF_MIN) / (EFF_MAX - EFF_MIN),
        (g->pass - PASS_MIN) / (PASS_MAX - PASS_MIN),
    };
    Color cols[7] = {
        element_colour(0), element_colour(1), element_colour(2),
        { 230, 230, 235, 255 }, { 230, 230, 235, 255 },
        { 90, 220, 230, 255 }, { 240, 200, 80, 255 },
    };
    float bw = 5.0f, gap = 2.0f;
    for (int k = 0; k < 7; k++) {
        float bx = x + k * (bw + gap);
        DrawRectangle((int)bx, (int)y, (int)bw, (int)h, (Color){ 22, 28, 40, 255 });
        float v = clampf(vals[k], 0.0f, 1.0f);
        DrawRectangle((int)bx, (int)(y + h * (1.0f - v)), (int)bw, (int)(h * v) + 1, cols[k]);
    }
    return 7 * (bw + gap);
}

static int draw_icon(const Genome *g, float x, float y, float h, float unit, float fs, float avail) {
    float need = g->need[0] + g->need[1] + g->need[2];
    float waste = g->waste[0] + g->waste[1] + g->waste[2];
    int has_waste = waste > 0.05f;
    float arrow_w = fs * 1.4f;
    float w = need * unit + arrow_w + (has_waste ? waste * unit : fs * 2.4f);
    if (need <= 0.05f || w > avail) return 0;
    draw_strips(g->need, x, y, h, unit, fs);
    float ax = x + need * unit;
    DrawText("->", (int)(ax + arrow_w * 0.15f), (int)(y + h * 0.2f), (int)(fs * 0.8f), (Color){ 220, 230, 240, 255 });
    float bx = ax + arrow_w;
    if (!has_waste) {
        DrawText("none", (int)bx, (int)(y + h * 0.2f), (int)(fs * 0.7f), (Color){ 220, 230, 240, 255 });
        return 1;
    }
    draw_strips(g->waste, bx, y, h, unit, fs);
    return 1;
}

/* Treemap: the rectangle is split between items in proportion to their counts, by splitting
   the list in two at the point where each half is closest to half the total, along the longer
   side. Each item gets an area proportional to its count. */
static void treemap(const int *cnt, const Color *col, int n, float x, float y, float w, float h) {
    if (n <= 0) return;
    if (n == 1) {
        DrawRectangle((int)x, (int)y, (int)ceilf(w), (int)ceilf(h), col[0]);
        DrawRectangleLines((int)x, (int)y, (int)ceilf(w), (int)ceilf(h), (Color){ 6, 10, 18, 255 });
        return;
    }
    float total = 0;
    for (int i = 0; i < n; i++) total += cnt[i];
    int k = 1;
    float acc = cnt[0], best = 1e30f;
    for (int i = 1; i < n; i++) {
        float d = fabsf(acc - total / 2);
        if (d < best) { best = d; k = i; }
        acc += cnt[i];
    }
    float frac = 0;
    for (int i = 0; i < k; i++) frac += cnt[i];
    frac /= total;
    if (w >= h) treemap(cnt, col, k, x, y, w * frac, h),
                treemap(cnt + k, col + k, n - k, x + w * frac, y, w * (1 - frac), h);
    else        treemap(cnt, col, k, x, y, w, h * frac),
                treemap(cnt + k, col + k, n - k, x, y + h * frac, w, h * (1 - frac));
}

static void life_draw(float t) {
    (void)t;
    int W = GetScreenWidth(), H = GetScreenHeight();
    float main_w = W * (1.0f - PANEL_FRAC);
    float cell = fminf(main_w / GW, (float)H / GH);
    float gw = GW * cell, gh = GH * cell;
    float ox = (main_w - gw) * 0.5f, oy = (H - gh) * 0.5f;

    /* ground: one texture upload per frame, drawn scaled with point sampling */
    for (int c = 0; c < NCELLS; c++) {
        g_pix[c] = (Color){
            (unsigned char)clampf(g_ground[c][0] * 2.0f, 0, 255),
            (unsigned char)clampf(g_ground[c][1] * 2.0f, 0, 255),
            (unsigned char)clampf(g_ground[c][2] * 2.0f, 0, 255), 255 };
    }
    UpdateTexture(g_tex, g_pix);
    DrawTexturePro(g_tex, (Rectangle){ 0, 0, GW, GH }, (Rectangle){ ox, oy, gw, gh },
                   (Vector2){ 0, 0 }, 0.0f, WHITE);

    /* organisms: a smaller square inside their pixel, so the ground still shows around them */
    float inset = cell * 0.2f;
    for (int c = 0; c < NCELLS; c++) {
        if (!g_org[c].alive) continue;
        int x = c % GW, y = c / GW;
        float e = clampf(g_org[c].energy * 12.0f + 90.0f, 90.0f, 255.0f);
        Color col = genome_colour(&g_org[c].g, (unsigned char)e);
        DrawRectangleRec((Rectangle){ ox + x * cell + inset, oy + y * cell + inset,
                                      cell - 2 * inset, cell - 2 * inset }, col);
    }

    /* side panel: an area chart of the top populations over two minutes, then one row per
       species with at least MIN_SHOWN members: swatch, count, recipe icon, and energy gain. */
    float px = main_w + 10;
    float pr = W - 10.0f;                              /* right edge of the panel content */
    int fs = H / 40;
    DrawRectangle((int)main_w, 0, W - (int)main_w, H, (Color){ 6, 10, 18, 255 });
    DrawText("populations", (int)px, fs / 2, fs, (Color){ 120, 220, 255, 255 });

    /* treemap of the populations: the largest species (and the rest of the organisms) as
       rectangles whose areas are proportional to their counts */
    float side = fminf(pr - px, H * 0.3f);
    float cy0 = fs * 2.2f;
    int cnt[TM_MAX + 1];
    Color tcol[TM_MAX + 1];
    int tn = 0, used = 0;
    for (int s2 = 0; s2 < g_nspecies && tn < TM_MAX; s2++) {
        if (g_species[s2].count <= 0) continue;
        cnt[tn] = g_species[s2].count;
        tcol[tn] = genome_colour(&g_species[s2].rep, 255);
        used += g_species[s2].count;
        tn++;
    }
    if (g_norg > used) { cnt[tn] = g_norg - used; tcol[tn] = (Color){ 90, 96, 110, 255 }; tn++; }
    treemap(cnt, tcol, tn, px, cy0, side, side);
    DrawRectangleLines((int)px, (int)cy0, (int)side, (int)side, (Color){ 120, 220, 255, 255 });
    DrawText(TextFormat("%d organisms", g_norg), (int)px, (int)(cy0 + side + 2), (int)(fs * 0.7f),
             (Color){ 120, 140, 160, 255 });
    float cy1 = cy0 + side;

    /* species rows */
    float row_h = fs * 1.9f;
    int footer_h = (int)(fs * 1.6f);
    int y = (int)cy1 + fs * 2 + 4;
    int total = 0;                                   /* species that qualify to be listed */
    for (int s = 0; s < g_nspecies; s++) if (g_species[s].count >= MIN_SHOWN) total++;
    int room = (int)((H - footer_h - y) / row_h);
    int shown = 0;
    for (int s = 0; s < g_nspecies && shown < total && shown < room; s++) {
        const Species *sp = &g_species[s];
        Color col = genome_colour(&sp->rep, 255);
        DrawRectangle((int)px, y + fs / 4, fs, fs, col);
        char cnt[16];
        snprintf(cnt, sizeof cnt, "%d", sp->count);
        int cw = MeasureText(cnt, (int)(fs * 0.8f));
        DrawText(cnt, (int)px + fs + 6, y + fs / 4, (int)(fs * 0.8f), (Color){ 220, 230, 240, 255 });
        char gain[24];
        snprintf(gain, sizeof gain, "(%+.1f)", gain_of(&sp->rep));
        int gw2 = MeasureText(gain, (int)(fs * 0.75f));
        DrawText(gain, (int)(pr - gw2), y + fs / 4 + fs / 8, (int)(fs * 0.75f), (Color){ 150, 200, 170, 255 });
        float bx0 = px + fs + 6 + cw + 8;
        float bars_w = draw_channel_bars(&sp->rep, bx0, y + fs / 4, fs);
        float ix = bx0 + bars_w + 6, iend = pr - gw2 - 8;
        float unit = fs * 0.45f;
        if (!draw_icon(&sp->rep, ix, y + fs / 4, fs, unit, fs * 0.8f, iend - ix)) {
            char recipe[96];
            format_recipe(&sp->rep, recipe, sizeof recipe);
            /* shrink the text to fit the space before the gain */
            float tsize = fs * 0.7f;
            float tw = (float)MeasureText(recipe, (int)tsize);
            if (tw > iend - ix) tsize = fmaxf(fs * 0.4f, tsize * (iend - ix) / tw);
            DrawText(recipe, (int)ix, (int)(y + fs / 4 + fs / 8), (int)tsize, (Color){ 220, 230, 240, 255 });
        }
        y += (int)row_h;
        shown++;
    }
    if (!total) DrawText("no species with 5+ members yet", (int)px, y, (int)(fs * 0.8f),
                         (Color){ 120, 140, 160, 255 });
    else if (shown < total) DrawText(TextFormat("+ %d more species (smaller)", total - shown),
                                     (int)px, H - footer_h, (int)(fs * 0.8f), (Color){ 120, 140, 160, 255 });
}

static void life_hud(float t) {
    (void)t;
    int fs = GetScreenHeight() / 40;
    DrawText(TextFormat("tick %u | organisms %d | species %d", g_tick, g_norg, g_nspecies),
             fs / 2, fs / 2 + fs + 4, fs, (Color){ 120, 220, 255, 255 });
}

const Scene scene_life = { "life", SCENE_SECS, life_init, life_update, life_draw, life_hud };
