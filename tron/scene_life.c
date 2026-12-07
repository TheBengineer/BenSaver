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
#define UPKEEP      0.3f           /* energy an organism loses per tick */
#define CHILD_ENERGY 4.0f          /* energy a newborn starts with; the parent pays the same */
#define SOURCE_EDGE 3.0f           /* green on the top row, blue on the bottom row, per tick */
#define VENT_RED    20.0f          /* red added per tick at each vent */
#define NVENTS      8
#define SEED_EVERY  20             /* ticks between random newcomers */
#define SEED_FRACTION 0.05f        /* newcomers only while the grid is this empty */
#define MIN_EMPTY_NEIGHBOURS 2     /* divide only when there is room around the organism */
#define MIN_SHOWN   5              /* species with fewer members are not listed */
#define MAX_SPECIES 512
#define PANEL_FRAC  0.22f
#define WARMUP_TICKS 300
#define SCENE_SECS  600.0f

static const float ENERGY_OF[3] = { 1.0f, 2.0f, 3.0f };   /* energy content: R, G, B */

typedef struct {
    unsigned char need[3];     /* 0..4 of each colour consumed per conversion */
    unsigned char waste[3];    /* 0..6 of each colour released per conversion */
    float intake[3];           /* 0..0.3 fraction of the ground's colour drawn in each tick */
    float yield;               /* 0.2..1.0 energy per unit of energy content converted */
    float divide_at;           /* 10..40 energy needed to divide */
} Genome;

typedef struct {
    Genome g;
    float bag[3];              /* colour the organism carries */
    float energy;
    int alive;
    unsigned int born;         /* tick it was born in; newborns sit out their first tick */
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

static float frand(float a, float b) { return a + (b - a) * ((float)rand() / (float)RAND_MAX); }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* Energy gained by one conversion: yield times (energy in - energy out). A genome is only
   worth anything when this is positive, so energy cannot be made from nothing. */
static float gain_of(const Genome *g) {
    float in = 0, out = 0;
    for (int c = 0; c < 3; c++) {
        in  += g->need[c]  * ENERGY_OF[c];
        out += g->waste[c] * ENERGY_OF[c];
    }
    return g->yield * (in - out);
}

static int genome_viable(const Genome *g) {
    int total = g->need[0] + g->need[1] + g->need[2];
    return total >= 1 && gain_of(g) > 0;
}

static Genome random_genome(void) {
    for (;;) {
        Genome g;
        for (int c = 0; c < 3; c++) {
            g.need[c] = (unsigned char)(rand() % 3);
            g.waste[c] = (unsigned char)(rand() % 5);
            g.intake[c] = frand(0.05f, 0.3f);
        }
        g.yield = frand(0.4f, 1.0f);
        g.divide_at = frand(12.0f, 20.0f);
        if (genome_viable(&g)) return g;
    }
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* Each integer gene changes with probability 0.03 by one step; each float gene by a small
   random amount with the same probability. */
static void mutate(Genome *g) {
    for (int c = 0; c < 3; c++) {
        if (frand(0, 1) < 0.03f) g->need[c] = (unsigned char)clampi(g->need[c] + (rand() % 2 ? 1 : -1), 0, 4);
        if (frand(0, 1) < 0.03f) g->waste[c] = (unsigned char)clampi(g->waste[c] + (rand() % 2 ? 1 : -1), 0, 6);
        if (frand(0, 1) < 0.03f) g->intake[c] = clampf(g->intake[c] + frand(-0.03f, 0.03f), 0.0f, 0.3f);
    }
    if (frand(0, 1) < 0.03f) g->yield = clampf(g->yield + frand(-0.05f, 0.05f), 0.2f, 1.0f);
    if (frand(0, 1) < 0.03f) g->divide_at = clampf(g->divide_at + frand(-1.0f, 1.0f), 10.0f, 40.0f);
}

/* The key is the integer recipe (need and waste). Floats do not split species. */
static unsigned int species_key(const Genome *g) {
    unsigned int n = ((g->need[0] * 5u + g->need[1]) * 5u + g->need[2]);
    unsigned int w = ((g->waste[0] * 7u + g->waste[1]) * 7u + g->waste[2]);
    return n * 343u + w;
}

/* Colour of a species: what it eats. Pure red eaters are red, mixed eaters are mixed. */
static Color genome_colour(const Genome *g, unsigned char alpha) {
    int r = 60 + g->need[0] * 48, gr = 60 + g->need[1] * 48, b = 60 + g->need[2] * 48;
    return (Color){ (unsigned char)clampi(r, 0, 255), (unsigned char)clampi(gr, 0, 255),
                    (unsigned char)clampi(b, 0, 255), alpha };
}

static int neighbour(int c, int dir) {    /* 0 up, 1 right, 2 down, 3 left; -1 at the edge */
    int x = c % GW, y = c / GW;
    if (dir == 0) y--; else if (dir == 1) x++; else if (dir == 2) y++; else x--;
    if (x < 0 || x >= GW || y < 0 || y >= GH) return -1;
    return y * GW + x;
}

static void place(int c, const Genome *g) {
    memset(&g_org[c], 0, sizeof g_org[c]);
    g_org[c].g = *g;
    g_org[c].energy = CHILD_ENERGY;
    g_org[c].alive = 1;
    g_org[c].born = g_tick;
    g_norg++;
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

    for (int k = 0; k < NCELLS; k++) {
        int c = g_order[k];
        Org *o = &g_org[c];
        if (!o->alive || o->born == g_tick) continue;

        /* intake: draw a fraction of each colour from the ground into the bag, up to a cap */
        for (int ch = 0; ch < 3; ch++) {
            float cap = 3.0f * o->g.need[ch] + 0.5f;
            float room = cap - o->bag[ch];
            float take = g_ground[c][ch] * o->g.intake[ch];
            if (take > room) take = room;
            if (take < 0) take = 0;
            g_ground[c][ch] -= take;
            o->bag[ch] += take;
        }

        /* convert: spend the needed colours for energy, and release the waste into the ground */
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

        /* upkeep and death: a dead organism releases its bag */
        o->energy -= UPKEEP;
        if (o->energy <= 0) {
            for (int ch = 0; ch < 3; ch++) g_ground[c][ch] = fminf(255.0f, g_ground[c][ch] + o->bag[ch]);
            o->alive = 0;
            g_norg--;
            continue;
        }

        /* divide: needs energy and room around it; the child is a mutated copy */
        if (o->energy >= o->g.divide_at) {
            int empty[4], nempty = 0;
            for (int d = 0; d < 4; d++) {
                int n = neighbour(c, d);
                if (n >= 0 && !g_org[n].alive) empty[nempty++] = n;
            }
            if (nempty >= MIN_EMPTY_NEIGHBOURS) {
                int dest = empty[rand() % nempty];
                Genome child = o->g;
                mutate(&child);
                o->energy -= CHILD_ENERGY;
                place(dest, &child);
            }
        }
    }

    /* diffusion and decay of the ground; the grid edge reflects (no neighbour there) */
    for (int c = 0; c < NCELLS; c++) {
        int x = c % GW, y = c / GW;
        int nb[4] = { y > 0 ? c - GW : c, y < GH - 1 ? c + GW : c,
                      x > 0 ? c - 1 : c, x < GW - 1 ? c + 1 : c };
        for (int ch = 0; ch < 3; ch++) {
            float here = g_ground[c][ch];
            float sum = 0;
            for (int d = 0; d < 4; d++) sum += g_ground[nb[d]][ch];
            float v = here + DIFFUSE * (sum - 4.0f * here);
            g_scratch[c][ch] = clampf(v * (1.0f - DECAY), 0.0f, 255.0f);
        }
    }
    memcpy(g_ground, g_scratch, sizeof g_ground);

    /* newcomers, so a dying world can recover; only while it is mostly empty */
    if (g_tick % SEED_EVERY == 0 && g_norg < SEED_FRACTION * NCELLS) {
        for (int tries = 0; tries < 50; tries++) {
            int c = rand() % NCELLS;
            if (!g_org[c].alive) { Genome g = random_genome(); place(c, &g); break; }
        }
    }
}

static void update_species(void) {
    g_nspecies = 0;
    for (int c = 0; c < NCELLS; c++) {
        if (!g_org[c].alive) continue;
        unsigned int key = species_key(&g_org[c].g);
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
    memset(g_ground, 0, sizeof g_ground);
    memset(g_org, 0, sizeof g_org);
    g_norg = 0;
    g_tick = 0;
    g_tick_acc = 0;
    g_species_timer = 0;
    for (int i = 0; i < NCELLS; i++) g_order[i] = i;
    for (int v = 0; v < NVENTS; v++) g_vents[v] = rand() % NCELLS;
    for (int i = 0; i < 300; i++) {
        int c = rand() % NCELLS;
        if (!g_org[c].alive) { Genome g = random_genome(); place(c, &g); }
    }
    for (int t = 0; t < WARMUP_TICKS; t++) world_tick();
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

static void format_recipe(const Genome *g, char *out, size_t n) {
    const char letters[3] = { 'R', 'G', 'B' };
    int pos = 0;
    out[0] = 0;
    for (int c = 0; c < 3; c++)
        if (g->need[c]) pos += snprintf(out + pos, n - pos, "%s%d%c", pos ? " " : "", g->need[c], letters[c]);
    if (!pos) pos += snprintf(out + pos, n - pos, "nothing");
    pos += snprintf(out + pos, n - pos, "  ->");
    for (int c = 0; c < 3; c++)
        if (g->waste[c]) pos += snprintf(out + pos, n - pos, " %d%c", g->waste[c], letters[c]);
    if (!g->waste[0] && !g->waste[1] && !g->waste[2]) snprintf(out + pos, n - pos, " none");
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

    /* side panel: populations */
    float px = main_w + 10;
    int fs = H / 40;
    DrawRectangle((int)main_w, 0, W - (int)main_w, H, (Color){ 6, 10, 18, 255 });
    DrawText("populations", (int)px, fs / 2, fs, (Color){ 120, 220, 255, 255 });
    int row_h = (int)(fs * 2.1f);
    int y = fs / 2 + fs + fs / 2;
    int shown = 0;
    for (int s = 0; s < g_nspecies && y + row_h < H; s++) {
        if (g_species[s].count < MIN_SHOWN) break;   /* sorted, so the rest are smaller */
        Color col = genome_colour(&g_species[s].rep, 255);
        DrawRectangle((int)px, y + fs / 4, fs, fs, col);
        char recipe[96];
        format_recipe(&g_species[s].rep, recipe, sizeof recipe);
        DrawText(TextFormat("%d  %s", g_species[s].count, recipe), (int)px + fs + fs / 3,
                 y + fs / 4, (int)(fs * 0.8f), (Color){ 220, 230, 240, 255 });
        y += row_h;
        shown++;
    }
    if (!shown) DrawText("no species with 5+ members yet", (int)px, y, (int)(fs * 0.8f),
                         (Color){ 120, 140, 160, 255 });
}

static void life_hud(float t) {
    (void)t;
    int fs = GetScreenHeight() / 40;
    DrawText(TextFormat("tick %u | organisms %d | species %d", g_tick, g_norg, g_nspecies),
             fs / 2, fs / 2 + fs + 4, fs, (Color){ 120, 220, 255, 255 });
}

const Scene scene_life = { "life", SCENE_SECS, life_init, life_update, life_draw, life_hud };
