/*
 * scene_grid.c - a country grows from the coast into an industrial power grid, in two phases.
 *
 * Phase 1, pre-population (150 s, about 3000 years): a seeded continent with coastline, rivers
 * and forests. Fishing villages bud along the coast and grow into trading ports; an inland
 * lumber camp in a big forest sends timber to a coastal town, which becomes a shipyard. Population
 * spreads up rivers. Ships unload at river-mouth warehouses, where a river turns from slow and deep
 * to fast and shallow; wagons carry the cargo inland. Prospectors strike coal and ore, and a
 * water-powered works goes up on the nearest rapids: the industrial revolution.
 *
 * Phase 2, power grid (180 s): coal plants at the coal pockets, hydroelectric dams at the rapids
 * choke points of the major rivers, and transmission lines that connect every town. A town grows
 * only into the spare power of its grid; once connected it grows fast, which creates demand for
 * more plants. Unconnected towns barely grow.
 *
 * The whole run (map, towns, timing) is deterministic from the seed given to init.
 * Keys and flags are in main.c; this file implements the Scene interface only.
 */
#include "scene.h"
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GW        160               /* map grid */
#define GH        110
#define NCELL     (GW * GH)
#define P1_LEN    150.0f            /* phase 1 seconds */
#define P2_LEN    180.0f            /* phase 2 seconds */
#define P3_LEN    150.0f            /* phase 3 seconds: growth under disaster */
#define SCENE_SECS (P1_LEN + P2_LEN + P3_LEN)
#define COST_COAL 300.0f            /* capital cost of a plant, in cash */
#define COST_HYDRO 450.0f

#define MAXT      256               /* towns */
#define MAXP      32                /* power plants and dams */
#define MAXE      512               /* transmission lines */
#define MAXS      16                /* ships in transit */
#define MAXPATH   1100              /* cells on a ship's sea-and-river route */
#define MAXG      64                /* wagons */
#define MAXTM     16                /* timber routes */
#define MAXPK     8                 /* ore and coal pockets */
#define MAXWS     8                 /* warehouse sites */
#define MAXHY     40                /* dam sites */
#define MAXLOG    64

#define INF_STEPS 1e8f
#define NODE_PLANT(j) (MAXT + (j))  /* node ids: towns 0..MAXT-1, then plants */

enum { K_VILLAGE, K_PORT, K_LUMBER, K_RIVER, K_WAREHOUSE, K_FACTORY, K_MINE, K_FARM, K_MILL };
enum { SITE_COAST, SITE_FOREST, SITE_RIVERSIDE, SITE_ANY, SITE_FARM };
enum { G_COAL, G_ORE, G_FOOD, G_TIMBER, G_PLANKS, G_METAL, NG };   /* goods */

typedef struct { int x, y, i, kind, shipyard, linked, coastal, pocket, city; float pop, cap, demand, sat;
                 float stk[NG], prod[NG], cons[NG]; char name[24]; } Town;   /* linked: warehouses keep port+1 */
typedef struct { int x, y, i, pocket, coal, built, battery, objected; float mw, prog, buildT, down_until, obj_until;
                 char name[24]; } Plant;
typedef struct { int a, b; float p; int down; float repair; int inter; } Edge;   /* node ids; down = cut by a storm; inter = interconnector */
typedef struct { int active, port, wh, n; float p; int px[MAXPATH], py[MAXPATH]; } Ship;
typedef struct { int active, from, to_town; float ax, ay, bx, by, p, delay; } Wagon;
typedef struct { int from, to; float p; } Timber;
typedef struct { int x, y, coal, disc; } Pocket;
typedef struct { int a, b, grade; float load, p; int pofs, plen; } Route;   /* a road, highway or rail: its cells are in PATHPOOL from pofs */
typedef struct { int pk; float at; } Pending;

static const char *NAMES[] = { "Al", "Bor", "Cal", "Del", "Esk", "Fen", "Gar", "Hol", "Ivo", "Jun", "Kel",
                               "Lom", "Mar", "Nor", "Ost", "Pell", "Rav", "Sol", "Tor", "Ula", "Vey", "Wen", "Yar", "Zed" };
static const char *ENDS[] = { "ford", "mouth", "holm", "by", "wick", "stad", "haven", "dale", "mere", "burg" };
static const int DX[8] = { 1, 1, 0, -1, -1, -1, 0, 1 }, DY[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };

/* ---- random: xorshift32, reseeded from the init seed ---- */
static uint32_t rs = 1;
static uint32_t rnd_u32(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static float frnd(void) { return (float)(rnd_u32() >> 8) * (1.0f / 16777216.0f); }
static float frand(float a, float b) { return a + (b - a) * frnd(); }

/* ---- value noise ---- */
static float vhash(int x, int y, uint32_t s) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (float)(h & 0xffffffu) / 16777216.0f;
}
static float vnoise(float x, float y, uint32_t s) {
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float xf = x - xi, yf = y - yi;
    float u = xf * xf * (3 - 2 * xf), v = yf * yf * (3 - 2 * yf);
    float a = vhash(xi, yi, s), b = vhash(xi + 1, yi, s), c = vhash(xi, yi + 1, s), d = vhash(xi + 1, yi + 1, s);
    return a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v;
}
static float fbm(float x, float y, int oct, uint32_t s) {
    float sum = 0, amp = 0.5f, f = 1, norm = 0;
    for (int i = 0; i < oct; i++) { sum += amp * vnoise(x * f, y * f, s + i); norm += amp; amp *= 0.5f; f *= 2.02f; }
    return sum / norm;
}

/* ---- map ---- */
static float Ele[NCELL], Ef[NCELL], Sea, Acc[NCELL], ToSea[NCELL], Slope[NCELL], Forest[NCELL], Score[NCELL];
static uint8_t Land[NCELL], River[NCELL], Major[NCELL], Fast[NCELL], RiverSide[NCELL];
static int DSea[NCELL], Recv[NCELL], Idx[NCELL], NIdx;
static int FastCells[NCELL], NFast, RiverCells[NCELL], NRiver;
static int WSites[MAXWS], NWS, Hydro[MAXHY], NHy;
static Pocket PK[MAXPK];
static int NPK;
#define HR 4                       /* terrain texture is HR x the grid, for crisp coasts and labels */
#define TW (GW * HR)
#define TH (GH * HR)
static Color MapPix[TW * TH];
static Texture2D MapTex;
static int MapTexLoaded;

static const float *g_key;                     /* sort key for the comparators below */
static int cmp_asc(const void *a, const void *b) {
    float x = g_key[*(const int *)a], y = g_key[*(const int *)b];
    return (x > y) - (x < y);
}
static int cmp_desc(const void *a, const void *b) {
    float x = g_key[*(const int *)a], y = g_key[*(const int *)b];
    return (y > x) - (y < x);
}
static int cmp_float(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

/* binary min-heap for the priority-flood pass */
static float hk[NCELL];
static int hv[NCELL], hn;
static void hpush(float k, int v) {
    int c = hn++;
    hk[c] = k; hv[c] = v;
    while (c > 0) {
        int p = (c - 1) / 2;
        if (hk[p] <= hk[c]) break;
        float tk = hk[p]; hk[p] = hk[c]; hk[c] = tk;
        int tv = hv[p]; hv[p] = hv[c]; hv[c] = tv;
        c = p;
    }
}
static int hpop(void) {
    int top = hv[0];
    hn--;
    if (hn > 0) {
        hk[0] = hk[hn]; hv[0] = hv[hn];
        int c = 0;
        for (;;) {
            int l = 2 * c + 1, r = l + 1, m = c;
            if (l < hn && hk[l] < hk[m]) m = l;
            if (r < hn && hk[r] < hk[m]) m = r;
            if (m == c) break;
            float tk = hk[m]; hk[m] = hk[c]; hk[c] = tk;
            int tv = hv[m]; hv[m] = hv[c]; hv[c] = tv;
            c = m;
        }
    }
    return top;
}

static void generate_map(void) {
    /* continent: a few overlapping lobes plus ragged noise */
    int nl = 2 + (int)(rnd_u32() % 3);
    float lx[4], ly[4], lr[4];
    for (int l = 0; l < nl; l++) {
        lx[l] = GW * (0.25f + 0.5f * frnd());
        ly[l] = GH * (0.25f + 0.5f * frnd());
        lr[l] = fminf(GW, GH) * (0.22f + 0.14f * frnd());
    }
    uint32_t sa = rnd_u32(), sb = rnd_u32(), sf = rnd_u32(), sc = rnd_u32(), sd = rnd_u32(), se = rnd_u32();
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            float m = -1;
            for (int l = 0; l < nl; l++) {
                float d = hypotf(x - lx[l], y - ly[l]) / lr[l];
                m = fmaxf(m, 1 - d * d);
            }
            /* a sea border: land sinks within a fifth of the grid of each edge, so the island never reaches the frame */
            float ex = fminf((float)x, (float)(GW - 1 - x)) / (GW * 0.16f);
            float ey = fminf((float)y, (float)(GH - 1 - y)) / (GH * 0.16f);
            float edge = fminf(1.0f, fminf(ex, ey));
            /* a linear cone: the land falls away at a steady slope toward the frame, not a cliff */
            /* ridges: where the land is high, ridged noise makes peaks and spurs instead of a round dome */
            float rd = 1.0f - fabsf(2.0f * fbm(x / 2.5f, y / 2.5f, 3, sc) - 1.0f);
            float spike = rd * rd * rd * rd * rd * 1.6f * (0.3f + 0.7f * fmaxf(0.0f, m));
            /* fjords: a large, slow noise field whose zero line is a thin winding channel; the channel sinks into the sea */
            float zf = fabsf(2.0f * fbm(x / 14.0f, y / 14.0f, 3, sd) - 1.0f);
            float fjord = expf(-(zf * zf) / (0.05f * 0.05f));   /* 1 along the channel, falling off either side */
            Ele[y * GW + x] = 0.85f * m + spike + 0.42f * fbm(x / 12.0f, y / 12.0f, 5, sa) + 0.10f * fbm(x / 4.0f, y / 4.0f, 2, sb)
                              + 0.55f * (fbm(x / 38.0f, y / 38.0f, 3, se) - 0.5f) * 2.0f   /* continent: big, slow swells */
                              - 1.1f * (1 - edge) - 1.2f * fjord * edge;
        }
    /* sea level chosen so about 40% of cells are land */
    static float tmp[NCELL];
    memcpy(tmp, Ele, sizeof tmp);
    qsort(tmp, NCELL, sizeof(float), cmp_float);
    Sea = tmp[(int)(NCELL * 0.45f)];
    for (int i = 0; i < NCELL; i++) Land[i] = Ele[i] >= Sea;
    /* a hard sea band at the frame, so no land can reach the edge whatever the noise adds up to */
    int mx = (int)(GW * 0.05f), my = (int)(GH * 0.05f);
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++)
            if (x < mx || x >= GW - mx || y < my || y >= GH - my) Land[y * GW + x] = 0;

    /* distance from the sea, in 4-neighbour steps */
    static int q[NCELL];
    int qh = 0, qt = 0;
    for (int i = 0; i < NCELL; i++) { DSea[i] = -1; if (!Land[i]) { DSea[i] = 0; q[qt++] = i; } }
    while (qh < qt) {
        int i = q[qh++], x = i % GW, y = i / GW;
        const int ax[4] = { 1, -1, 0, 0 }, ay[4] = { 0, 0, 1, -1 };
        for (int k = 0; k < 4; k++) {
            int nx = x + ax[k], ny = y + ay[k];
            if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
            int j = ny * GW + nx;
            if (DSea[j] < 0) { DSea[j] = DSea[i] + 1; q[qt++] = j; }
        }
    }

    /* priority flood from the sea: every land cell gets a route downhill to the sea */
    static uint8_t done[NCELL];
    memset(done, 0, sizeof done);
    for (int i = 0; i < NCELL; i++) Ef[i] = Ele[i];
    hn = 0;
    for (int i = 0; i < NCELL; i++) if (!Land[i]) { done[i] = 1; hpush(Ele[i], i); }
    while (hn > 0) {
        int i = hpop(), x = i % GW, y = i / GW;
        for (int k = 0; k < 8; k++) {
            int nx = x + DX[k], ny = y + DY[k];
            if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
            int j = ny * GW + nx;
            if (done[j]) continue;
            done[j] = 1;
            Ef[j] = fmaxf(Ele[j], Ef[i] + 1e-4f);
            hpush(Ef[j], j);
        }
    }

    /* land cells, high to low; receivers are the steepest lower neighbour */
    NIdx = 0;
    for (int i = 0; i < NCELL; i++) if (Land[i]) Idx[NIdx++] = i;
    g_key = Ef;
    qsort(Idx, NIdx, sizeof(int), cmp_desc);
    for (int i = 0; i < NCELL; i++) Recv[i] = -1;
    for (int n = 0; n < NIdx; n++) {
        int i = Idx[n], x = i % GW, y = i / GW;
        float bv = Ef[i];
        int best = -1;
        for (int k = 0; k < 8; k++) {
            int nx = x + DX[k], ny = y + DY[k];
            if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
            int j = ny * GW + nx;
            if (Ef[j] < bv) { bv = Ef[j]; best = j; }
        }
        Recv[i] = best;
    }
    for (int i = 0; i < NCELL; i++) Acc[i] = 1;
    for (int n = 0; n < NIdx; n++) {
        int i = Idx[n], r = Recv[i];
        if (r >= 0 && Land[r]) Acc[r] += Acc[i];
    }
    static float accs[NCELL];
    int na = 0;
    for (int n = 0; n < NIdx; n++) accs[na++] = Acc[Idx[n]];
    qsort(accs, na, sizeof(float), cmp_float);
    float thr = fmaxf(12.0f, accs[(int)(na * 0.975f)]);
    for (int i = 0; i < NCELL; i++) {
        River[i] = Land[i] && Acc[i] >= thr;
        Major[i] = River[i] && Acc[i] >= 2 * thr;
    }

    /* steps from each cell to the sea along the river (huge if it never reaches the sea) */
    for (int i = 0; i < NCELL; i++) ToSea[i] = INF_STEPS * 10;
    for (int n = NIdx - 1; n >= 0; n--) {
        int i = Idx[n], r = Recv[i];
        if (r < 0) continue;
        if (!Land[r]) ToSea[i] = 1;
        else if (ToSea[r] < INF_STEPS) ToSea[i] = ToSea[r] + 1;
    }

    /* rapids: the steepest 30% of river cells (arrays are reset here: they keep the last seed's values) */
    static float rsl[NCELL];
    int nrs = 0;
    for (int i = 0; i < NCELL; i++) { Slope[i] = 0; Fast[i] = 0; }
    for (int n = 0; n < NIdx; n++) {
        int i = Idx[n];
        if (River[i] && Recv[i] >= 0) { Slope[i] = Ele[i] - Ele[Recv[i]]; rsl[nrs++] = Slope[i]; }
    }
    qsort(rsl, nrs, sizeof(float), cmp_float);
    float sQ = nrs ? rsl[(int)(nrs * 0.7f)] : 0;
    NFast = 0; NRiver = 0;
    for (int n = 0; n < NIdx; n++) {
        int i = Idx[n];
        Fast[i] = River[i] && Slope[i] >= sQ && Slope[i] > 0;
        if (Fast[i]) FastCells[NFast++] = i;
    }
    for (int i = 0; i < NCELL; i++) if (River[i] && ToSea[i] < INF_STEPS) RiverCells[NRiver++] = i;

    /* warehouse sites: the first rapids upstream of a slow reach, near the sea */
    static int ws[NCELL];
    int nws = 0;
    for (int k = 0; k < NRiver; k++) {
        int i = RiverCells[k];
        if (Fast[i] && Recv[i] >= 0 && !Fast[Recv[i]] && ToSea[i] <= 30) ws[nws++] = i;
    }
    if (!nws) {
        for (int k = 0; k < NFast && nws < 20; k++) if (ToSea[FastCells[k]] < INF_STEPS) ws[nws++] = FastCells[k];
    }
    g_key = ToSea;
    qsort(ws, nws, sizeof(int), cmp_asc);
    NWS = 0;
    for (int k = 0; k < nws && NWS < MAXWS; k++) {
        int i = ws[k], x = i % GW, y = i / GW, ok = 1;
        for (int s = 0; s < NWS && ok; s++) {
            int j = WSites[s];
            if (hypotf((float)(j % GW - x), (float)(j / GW - y)) < 10) ok = 0;
        }
        if (ok) WSites[NWS++] = i;
    }

    /* hydro choke points: the strongest fast cells on the major rivers, spaced apart */
    static int hc[NCELL];
    int nhc = 0;
    for (int k = 0; k < NFast; k++) {
        int i = FastCells[k];
        if (Major[i]) { hc[nhc++] = i; Score[i] = Acc[i] * Slope[i]; }
    }
    g_key = Score;
    qsort(hc, nhc, sizeof(int), cmp_desc);
    NHy = 0;
    for (int k = 0; k < nhc && NHy < MAXHY; k++) {
        int i = hc[k], x = i % GW, y = i / GW, ok = 1;
        for (int s = 0; s < NHy && ok; s++) {
            int j = Hydro[s];
            if (hypotf((float)(j % GW - x), (float)(j / GW - y)) < 8) ok = 0;
        }
        if (ok) Hydro[NHy++] = i;
    }

    /* forest: fractal noise above a threshold, on land that is not river */
    for (int i = 0; i < NCELL; i++) {
        Forest[i] = 0;
        if (!Land[i] || River[i]) continue;
        float d = (fbm((i % GW) / 7.0f, (i / GW) / 7.0f, 3, sf) - 0.58f) * 3.5f;
        if (d > 0) Forest[i] = fminf(1.0f, d);
    }

    /* ore and coal pockets, inland of the coast */
    static int pc[NCELL];
    int npc = 0;
    for (int i = 0; i < NCELL; i++)
        if (Land[i] && !River[i] && DSea[i] >= 5 && Ele[i] - Sea > 0.05f) pc[npc++] = i;
    NPK = 0;
    for (int k = 0; k < 6 && npc > 0; k++) {
        for (int tries = 0; tries < 200; tries++) {
            int i = pc[rnd_u32() % npc], x = i % GW, y = i / GW, ok = 1;
            for (int s = 0; s < NPK && ok; s++)
                if (hypotf((float)(PK[s].x - x), (float)(PK[s].y - y)) < 16) ok = 0;
            if (ok) {
                PK[NPK].x = x; PK[NPK].y = y; PK[NPK].coal = (k % 2 == 0); PK[NPK].disc = 0;
                NPK++;
                break;
            }
        }
    }

    /* land beside a river that reaches the sea: where settlers push upriver */
    for (int i = 0; i < NCELL; i++) {
        RiverSide[i] = 0;
        if (!Land[i] || River[i]) continue;
        int x = i % GW, y = i / GW;
        for (int k = 0; k < 8; k++) {
            int nx = x + DX[k], ny = y + DY[k];
            if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
            int j = ny * GW + nx;
            if (River[j] && ToSea[j] < INF_STEPS) { RiverSide[i] = 1; break; }
        }
    }
}

/* bilinear sample of a per-cell field at continuous cell coordinates (cell centres at +0.5) */
static float samp(const float *a, float fx, float fy) {
    fx -= 0.5f; fy -= 0.5f;
    fx = fminf(fmaxf(fx, 0), GW - 1.001f);
    fy = fminf(fmaxf(fy, 0), GH - 1.001f);
    int x0 = (int)fx, y0 = (int)fy;
    float tx = fx - x0, ty = fy - y0;
    float a00 = a[y0 * GW + x0], a10 = a[y0 * GW + x0 + 1];
    float a01 = a[(y0 + 1) * GW + x0], a11 = a[(y0 + 1) * GW + x0 + 1];
    return (a00 + (a10 - a00) * tx) * (1 - ty) + (a01 + (a11 - a01) * tx) * ty;
}

/* terrain pixels at HR x the grid: the coastline is interpolated, rivers, forest and pockets
   come from their cells, and a little fine noise breaks up the flat colour */
static void build_pixels(void) {
    float maxH = 0;
    for (int i = 0; i < NCELL; i++) if (Land[i]) maxH = fmaxf(maxH, Ele[i] - Sea);
    uint32_t salt = rnd_u32();
    for (int Y = 0; Y < TH; Y++)
        for (int X = 0; X < TW; X++) {
            float gx = (X + 0.5f) / HR, gy = (Y + 0.5f) / HR;
            int cx = (int)gx, cy = (int)gy;
            if (cx >= GW) cx = GW - 1;
            if (cy >= GH) cy = GH - 1;
            int i = cy * GW + cx;
            float noise = vnoise(X * 0.22f, Y * 0.22f, salt) - 0.5f;
            float h = samp(Ele, gx, gy) - Sea + 0.012f * noise;
            Color c;
            if (h < 0) {
                float dep = -h;
                c = dep > 0.14f ? (Color){ 10, 43, 74, 255 } : dep > 0.06f ? (Color){ 18, 65, 112, 255 } : (Color){ 31, 95, 140, 255 };
            } else if (River[i]) {
                c = Fast[i] ? (Color){ 184, 236, 255, 255 } : (Color){ 44, 111, 174, 255 };
            } else if (h < 0.02f) {
                c = (Color){ 216, 198, 142, 255 };
            } else {
                float t = fminf(1.0f, h / (maxH * 0.9f));
                if (t < 0.5f) {
                    float u = t / 0.5f;
                    c = (Color){ (unsigned char)(84 + (140 - 84) * u), (unsigned char)(128 + (127 - 128) * u),
                                 (unsigned char)(64 + (87 - 64) * u), 255 };
                } else {
                    float u = fminf(1.0f, (t - 0.5f) / 0.4f);
                    c = (Color){ (unsigned char)(140 + (185 - 140) * u), (unsigned char)(127 + (177 - 127) * u),
                                 (unsigned char)(87 + (160 - 87) * u), 255 };
                }
                float f = samp(Forest, gx, gy);
                if (f > 0.02f) {
                    float al = fminf(0.9f, 0.35f + 0.55f * f);
                    c.r = (unsigned char)(c.r * (1 - al) + 18 * al);
                    c.g = (unsigned char)(c.g * (1 - al) + 64 * al);
                    c.b = (unsigned char)(c.b * (1 - al) + 30 * al);
                }
            }
            int k = Y * TW + X;
            int sh = (int)(noise * 10);          /* +/- 5 levels of grain */
            MapPix[k] = (Color){ (unsigned char)fminf(255, fmaxf(0, c.r + sh)), (unsigned char)fminf(255, fmaxf(0, c.g + sh)),
                                 (unsigned char)fminf(255, fmaxf(0, c.b + sh)), 255 };
        }
    if (!MapTexLoaded) {
        Image img = GenImageColor(TW, TH, BLACK);
        MapTex = LoadTextureFromImage(img);
        UnloadImage(img);
        SetTextureFilter(MapTex, TEXTURE_FILTER_BILINEAR);
        MapTexLoaded = 1;
    }
    UpdateTexture(MapTex, MapPix);
}

/* ---- simulation state ---- */
static Town T[MAXT];   static int nt;
static Plant PL[MAXP]; static int np;
static Edge E[MAXE];   static int ne;
static Ship SH[MAXS];  static int ns;
static Wagon WG[MAXG]; static int ng;
static Timber TM[MAXTM]; static int ntm;
static Pending PD[MAXPK]; static int npd;
static char LOGTXT[MAXLOG][112]; static float LOGT[MAXLOG]; static int LOGP[MAXLOG]; static int nlog;

static int phase;                /* 1 or 2 */
static float gt;                 /* seconds into the current phase */
static int year;
static int done;
static int era_started;
static float next_bud, next_lumber, next_river, next_ware;
static float p2_plan_t, p2_line_t;
static int p2_first_linked;
static unsigned int run_seed;

/* the society's advancement: each stage is reached once and logged */
static const char *STAGES[] = { "Coastal fishing", "Trade ports", "Shipbuilding", "Upriver settlement",
                                "River-mouth warehouses", "Industrial revolution", "Electric power", "Grid complete",
                                "Highways and rail", "Capital city and bank",
                                "Resilience under disaster" };
#define NSTAGES ((int)(sizeof STAGES / sizeof STAGES[0]))
static int stage;


static void logmsg(const char *fmt, ...) {
    int k = nlog % MAXLOG;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(LOGTXT[k], sizeof LOGTXT[k], fmt, ap);
    va_end(ap);
    LOGT[k] = gt;
    LOGP[k] = phase;
    nlog++;
}

static int town_index_free(void) { return nt < MAXT; }

static int dist_ok(int x, int y, float minD) {
    for (int t = 0; t < nt; t++) if (hypotf((float)(T[t].x - x), (float)(T[t].y - y)) < minD) return 0;
    return 1;
}

static int addtown(int x, int y, int kind, float pop) {
    int k = nt++;
    Town *t = &T[k];
    memset(t, 0, sizeof *t);
    t->x = x; t->y = y; t->i = y * GW + x;
    t->kind = kind; t->pop = pop; t->cap = (float)(kind == K_VILLAGE ? 260 : kind == K_PORT ? 700 :
                                                  kind == K_LUMBER ? 320 : kind == K_RIVER ? 300 :
                                                  kind == K_WAREHOUSE ? 450 : kind == K_MINE ? 200 :
                                                  kind == K_FARM ? 240 : kind == K_MILL ? 180 : 600);
    t->coastal = DSea[t->i] == 1;
    snprintf(t->name, sizeof t->name, "%s%s", NAMES[rnd_u32() % 24], ENDS[rnd_u32() % 10]);
    t->pocket = -1;
    return k;
}

/* farmland is flat: a cell's relief is its biggest height step to a neighbour, against a limit set from the map */
static float flat_thr = -1;
static float relief(int i) {
    int x = i % GW, y = i / GW;
    float m = 0;
    for (int k = 0; k < 8; k++) {
        int nx = x + DX[k], ny = y + DY[k];
        if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
        m = fmaxf(m, fabsf(Ele[i] - Ele[ny * GW + nx]));
    }
    return m;
}
static float flat_limit(void) {
    if (flat_thr < 0) {
        double s = 0;
        int n = 0;
        for (int i = 0; i < NCELL; i++) if (Land[i]) { s += relief(i); n++; }
        flat_thr = n ? (float)(0.8 * s / n) : 0.0f;
    }
    return flat_thr;
}

static int site_ok(int i, int mode) {
    switch (mode) {
    case SITE_COAST: return DSea[i] == 1;
    case SITE_ANY: return Land[i] && !River[i];
    case SITE_FARM: return Land[i] && !River[i] && Forest[i] < 0.1f && DSea[i] >= 3 && relief(i) <= flat_limit();
    case SITE_FOREST: return Forest[i] > 0.2f && DSea[i] >= 6;
    default: return RiverSide[i] == 1;
    }
}

/* like find_site, but of the candidates that pass, the one nearest (tx,ty) */
static int find_site_toward(float cx, float cy, float r, float minD, int mode, float tx, float ty) {
    int best = -1;
    float bd = 1e9f;
    for (int k = 0; k < 80; k++) {
        int x = (int)lroundf(cx + frand(-1, 1) * r), y = (int)lroundf(cy + frand(-1, 1) * r);
        if (x < 0 || y < 0 || x >= GW || y >= GH) continue;
        int i = y * GW + x;
        if (!Land[i] || River[i] || !site_ok(i, mode)) continue;
        if (!dist_ok(x, y, minD)) continue;
        float d = hypotf(x - tx, y - ty);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

/* random land cell within r of (cx,cy), minD from other towns; returns cell index or -1 */
static int find_site(float cx, float cy, float r, float minD, int mode) {
    for (int k = 0; k < 80; k++) {
        int x = (int)lroundf(cx + frand(-1, 1) * r), y = (int)lroundf(cy + frand(-1, 1) * r);
        if (x < 0 || y < 0 || x >= GW || y >= GH) continue;
        int i = y * GW + x;
        if (!Land[i] || River[i] || !site_ok(i, mode)) continue;
        if (!dist_ok(x, y, minD)) continue;
        return i;
    }
    return -1;
}

/* shortest route over sea cells (8-neighbour BFS), so ships follow the coast; returns the count
   written to out in order from `from` to `to`, or 0 if there is no water route */
static int water_path(int from, int to, int *out, int maxn) {
    static int prv[NCELL], q[NCELL];
    for (int i = 0; i < NCELL; i++) prv[i] = -2;
    int qh = 0, qt = 0;
    prv[from] = -1;
    q[qt++] = from;
    while (qh < qt) {
        int i = q[qh++];
        if (i == to) break;
        int x = i % GW, y = i / GW;
        for (int k = 0; k < 8; k++) {
            int nx = x + DX[k], ny = y + DY[k];
            if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
            int j = ny * GW + nx;
            /* ships use the sea and the river below the rapids; the rapids are a choke point they cannot pass */
            if ((Land[j] && !(River[j] && !Fast[j])) || prv[j] != -2) continue;
            prv[j] = i;
            q[qt++] = j;
        }
    }
    if (prv[to] == -2) return 0;
    int tmp[NCELL], n = 0;
    for (int c = to; c >= 0; c = prv[c]) tmp[n++] = c;
    if (n > maxn) return 0;
    for (int k = 0; k < n; k++) out[k] = tmp[n - 1 - k];
    return n;
}

static void add_ship(int port, int wh) {
    Ship *s = NULL;
    for (int k = 0; k < MAXS; k++) if (!SH[k].active) { s = &SH[k]; break; }
    if (!s) return;
    memset(s, 0, sizeof *s);
    s->active = 1; s->port = port; s->wh = wh;
    /* the river chain from the warehouse down to the sea: its last cell is the river mouth */
    int chain[400], nc = 0, c = T[wh].i, guard = 0;
    while (c >= 0 && Land[c] && guard++ < 400) { chain[nc++] = c; c = Recv[c]; }
    if (c >= 0) chain[nc++] = c;
    /* the route: port, then along the sea to the river mouth, then up the river to the warehouse */
    int n = 0;
    s->px[n] = T[port].x; s->py[n] = T[port].y; n++;
    int start = -1;
    int px0 = T[port].x, py0 = T[port].y;
    for (int k = 0; k < 8 && start < 0; k++) {
        int nx = px0 + DX[k], ny = py0 + DY[k];
        if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
        if (!Land[ny * GW + nx]) start = ny * GW + nx;
    }
    if (start >= 0 && nc > 0 && !Land[chain[nc - 1]]) {
        int wcells[MAXPATH];
        int nw = water_path(start, chain[nc - 1], wcells, MAXPATH - 400);
        for (int k = 0; k < nw; k++) { s->px[n] = wcells[k] % GW; s->py[n] = wcells[k] / GW; n++; }
    }
    /* up the river: the chain without its mouth cell, which the sea route already covers */
    int first = (n > 1) ? nc - 2 : nc - 1;
    for (int k = first; k >= 0 && n < MAXPATH; k--) { s->px[n] = chain[k] % GW; s->py[n] = chain[k] / GW; n++; }
    s->n = n;
}

static void add_wagons(int wh) {
    int near[8], nn = 0;
    for (int t = 0; t < nt && nn < 8; t++) {
        if (T[t].i == T[wh].i) continue;
        if ((T[t].kind == K_RIVER || T[t].kind == K_VILLAGE) &&
            hypotf((float)(T[t].x - T[wh].x), (float)(T[t].y - T[wh].y)) < 24) near[nn++] = t;
    }
    for (int k = 0; k < 2; k++) {
        Wagon *w = NULL;
        for (int m = 0; m < MAXG; m++) if (!WG[m].active) { w = &WG[m]; break; }
        if (!w) return;
        memset(w, 0, sizeof *w);
        w->active = 1; w->from = wh; w->delay = -0.3f * k;
        w->ax = T[wh].x; w->ay = T[wh].y;
        if (nn) { w->to_town = near[k % nn]; w->bx = T[w->to_town].x; w->by = T[w->to_town].y; }
        else { w->to_town = -1; w->bx = T[wh].x + frand(-6, 6); w->by = T[wh].y + frand(-6, 6); }
    }
}

static void build_factory(int pk) {
    float px = PK[pk].x, py = PK[pk].y;
    int best = -1;
    float bd = 45;
    for (int k = 0; k < NFast; k++) {
        int i = FastCells[k];
        float d = hypotf((float)(i % GW) - px, (float)(i / GW) - py);
        if (d < bd && dist_ok(i % GW, i / GW, 4)) { bd = d; best = i; }
    }
    if (best < 0) {
        bd = 45;
        for (int k = 0; k < NRiver; k++) {
            int i = RiverCells[k];
            float d = hypotf((float)(i % GW) - px, (float)(i / GW) - py);
            if (d < bd && dist_ok(i % GW, i / GW, 4)) { bd = d; best = i; }
        }
    }
    if (best < 0) best = (int)py * GW + (int)px;
    int f = addtown(best % GW, best / GW, K_FACTORY, 60);
    T[f].pocket = pk;
    logmsg("Water-powered works %s at %s, working the %s", Fast[best] ? "on the rapids" : "on the river",
           T[f].name, PK[pk].coal ? "coal" : "ore");
}

static float cash, reserve = 1.15f;     /* the utility's reserve margin, raised after each disaster */
static float drought_until, heat_until; /* drought cuts hydro output; heatwave raises demand */
static float unserved_mws;              /* demand that went unmet, in MW-seconds */
static float dhist[16];                 /* total demand, sampled every 2 s */
static int dh_n, ndis, nrepairs;
static float dh_timer, dis_next;

/* ---- economy: goods, freight, businesses and prices ---- */
#define MAXR      96                /* roads, highways and rail: town-to-town routes */
#define MAXBATT   3                 /* battery banks */
static const char *GOODN[NG] = { "coal", "ore", "food", "timber", "planks", "metal" };
static const float GOODBASE[NG] = { 1.0f, 1.2f, 1.5f, 1.0f, 2.0f, 3.0f };   /* price when stock is in balance */
static const char *GRADEN[3] = { "road", "highway", "rail" };
static const float ROAD_CAP[3] = { 2.5f, 6.0f, 14.0f };          /* goods per second a route carries */
static const float ROAD_COST[3] = { 30.0f, 120.0f, 260.0f };     /* to lay a road, or to upgrade to highway / rail */
static Route RT[MAXR]; static int nrt;
static float price[NG];
static float batt_cap, batt_store;     /* battery storage, pooled over the grid: capacity and charge, MW-s */
static float loan, loan_cap;           /* the capital's bank lends to the utility */
static int city_town = -1;             /* the capital, or -1 */
static float short_frac;               /* last step's unmet share of demand: factories cut load when it is high */
static float fc_power, fc_food, fc_planks, fc_ore;   /* the planners' forecasts, shown on the panel */
static float smoke, opinion, rev_freight;
static int nbatt, ninter;
static float biz_timer, fr_timer;

/* ---- surveyors: terrain cost, and teams that search from both ends of a route ---- */
#define MAXPOOL   24000             /* cells of laid-out route, all roads together */
#define MAXJOB    4                 /* routes surveyed at the same time */
#define SURV_RATE 900.0f            /* cells all surveying teams together cover per second */
#define CREW_RATE 8.0f              /* cells a crew paves per second, from each end */
#define SURV_EXP  7000              /* a survey gives up after this many closed cells: it takes a good route, not the best */
static float mcost[3][NCELL];       /* crossing cost per route grade: trade roads, highways, rail; sea is impassable */
static unsigned char cellroad[NCELL];   /* the grade + 1 of the road laid over each cell; 0 if none */
static float cellload[NCELL];       /* traffic over each cell: the loads of the routes that share it */
static unsigned char claim[NCELL];  /* bit j set: job j's teams have surveyed this cell */
static unsigned char planned[NCELL];   /* how many set-out paths cross this cell: a planned road others can merge onto */
static int PATHPOOL[MAXPOOL]; static int ptop;
typedef struct { float d; int c; } HN;
typedef struct {
    float dist[NCELL];
    int par[NCELL];
    unsigned char closed[NCELL];
    HN h[NCELL * 8 + 8];
    int nh;
} Team;
typedef struct {
    int active, stage, a, b, mode, upg, exp, len;   /* stage 0: surveying; 1: crews paving; upg: route index being replaced, or -1 */
    float budget, build, cost;
    Team team[2];                   /* team 0 starts at a, team 1 at b */
    int path[NCELL];
} Job;
static Job JOB[MAXJOB];

/* the cost of each cell is fixed for the map: flat dry land is cheap; forest, relief and rivers add to it */
static void route_costs(void) {
    for (int i = 0; i < NCELL; i++) {
        if (!Land[i]) { mcost[0][i] = mcost[1][i] = mcost[2][i] = 1e9f; continue; }
        float r = relief(i), rv = River[i] ? 1.0f : 0.0f, f = Forest[i];
        mcost[0][i] = 3.0f + 2.0f * f + 6.0f * r + 30.0f * rv;   /* a river crossing needs a bridge: dear */     /* trade road: distance is dear, so it climbs hills */
        mcost[1][i] = 1.0f + 1.0f * f + 60.0f * r + 25.0f * rv;    /* highway: steep ground is dear, so it goes round */
        mcost[2][i] = 1.0f + 2.0f * f + 400.0f * r + 40.0f * rv;   /* rail: very dear on slopes */
    }
}

static void init_run_state(void) {
    nt = np = ne = ns = ng = ntm = npd = 0;
    nlog = 0;
    phase = 1; gt = 0; year = 1; done = 0; era_started = 0; stage = 0;
    next_bud = 2; next_lumber = 14; next_river = 24; next_ware = 40;
    p2_plan_t = 0; p2_line_t = 0; p2_first_linked = 0;
    cash = 0; reserve = 1.15f; drought_until = 0; heat_until = 0; unserved_mws = 0;
    dh_n = 0; dh_timer = 0; ndis = 0; nrepairs = 0; dis_next = 0;
    for (int k = 0; k < MAXS; k++) SH[k].active = 0;
    for (int k = 0; k < MAXG; k++) WG[k].active = 0;
    nrt = 0; batt_cap = batt_store = loan = loan_cap = 0; city_town = -1; short_frac = 0;
    fc_power = fc_food = fc_planks = fc_ore = 0; smoke = 0; opinion = 100; rev_freight = 0;
    nbatt = ninter = 0; flat_thr = -1; biz_timer = 0; fr_timer = 0;
    route_costs(); memset(cellroad, 0, sizeof cellroad); memset(claim, 0, sizeof claim); memset(planned, 0, sizeof planned); ptop = 0;
    for (int k = 0; k < MAXJOB; k++) JOB[k].active = 0;
    for (int g = 0; g < NG; g++) price[g] = GOODBASE[g];
}

/* ---- phase 1: pre-population ---- */
static void step_p1(float dt) {
    float t = gt;
    year = 1 + (int)floorf(t * 20);

    for (int i = 0; i < nt; i++) T[i].pop += dt * 0.035f * T[i].pop * (1 - T[i].pop / T[i].cap);

    /* fishing villages bud along the coast */
    if (t >= next_bud) {
        next_bud = t + (t < 40 ? 1.5f : 3) + frnd() * (t < 40 ? 1.5f : 3);
        float tot = 0;
        for (int i = 0; i < nt; i++) if (T[i].coastal && T[i].kind != K_LUMBER) tot += T[i].pop;
        if (tot > 0 && nt < 130) {
            float r = frnd() * tot;
            int src = -1;
            for (int i = 0; i < nt; i++) {
                if (!T[i].coastal || T[i].kind == K_LUMBER) continue;
                r -= T[i].pop;
                src = i;
                if (r <= 0) break;
            }
            int s = find_site((float)T[src].x, (float)T[src].y, 12, 5, SITE_COAST);
            if (s >= 0 && town_index_free()) addtown(s % GW, s / GW, K_VILLAGE, 14);
        }
    }

    /* villages grow into trading ports */
    for (int i = 0; i < nt; i++)
        if (T[i].kind == K_VILLAGE && T[i].pop > 110) {
            T[i].kind = K_PORT;
            T[i].cap = fmaxf(T[i].cap, 700);
            logmsg("%s becomes a trading port", T[i].name);
        }

    /* inland lumber camps in big forests */
    if (t >= next_lumber) {
        next_lumber = t + 9 + frnd() * 6;
        int nlum = 0;
        for (int i = 0; i < nt; i++) if (T[i].kind == K_LUMBER) nlum++;
        if (t >= 16 && nlum < 7) {
            int s = find_site(GW / 2.0f, GH / 2.0f, (float)GW, 10, SITE_FOREST);
            if (s >= 0 && town_index_free()) {
                int k = addtown(s % GW, s / GW, K_LUMBER, 12);
                logmsg("Loggers settle %s in the forest, %d cells inland", T[k].name, DSea[s]);
            }
        }
    }

    /* timber: a big enough camp sends timber to the nearest coastal town, which becomes a shipyard */
    for (int i = 0; i < nt; i++) {
        if (T[i].kind != K_LUMBER || T[i].linked || T[i].pop < 35) continue;
        int tgt = -1;
        float bd = 1e9f;
        for (int j = 0; j < nt; j++) {
            if (!T[j].coastal || T[j].kind == K_LUMBER || T[j].kind == K_RIVER || T[j].pop < 40) continue;
            float d = hypotf((float)(T[j].x - T[i].x), (float)(T[j].y - T[i].y));
            if (d < bd) { bd = d; tgt = j; }
        }
        if (tgt < 0 || ntm >= MAXTM) continue;
        T[i].linked = 1;
        TM[ntm].from = i; TM[ntm].to = tgt; TM[ntm].p = 0; ntm++;
        if (!T[tgt].shipyard) {
            T[tgt].shipyard = 1;
            if (T[tgt].kind == K_VILLAGE) T[tgt].kind = K_PORT;
            T[tgt].cap = 900;
            logmsg("Timber from %s reaches %s: a shipyard springs up on the coast", T[i].name, T[tgt].name);
        }
    }

    /* settlers push up the rivers; while a pocket is unfound they push toward the nearest one */
    if (t >= next_river) {
        next_river = t + 5 + frnd() * 3;
        int nriv = 0;
        for (int i = 0; i < nt; i++) if (T[i].kind == K_RIVER) nriv++;
        int upk = -1;
        for (int p = 0; p < NPK && upk < 0; p++) if (!PK[p].disc) upk = p;
        float tot = 0;
        for (int i = 0; i < nt; i++) if (T[i].kind != K_LUMBER && T[i].pop > 40) tot += T[i].pop;
        if (nriv < 24 && (tot > 0 || upk >= 0)) {
            int src = -1;
            if (upk >= 0) {
                /* the town nearest the pocket is the source */
                float bd = 1e9f;
                for (int i = 0; i < nt; i++) {
                    if (T[i].kind == K_LUMBER || T[i].pop <= 40) continue;
                    float d = hypotf((float)(T[i].x - PK[upk].x), (float)(T[i].y - PK[upk].y));
                    if (d < bd) { bd = d; src = i; }
                }
            }
            if (src < 0) {
                float r = frnd() * tot;
                for (int i = 0; i < nt; i++) {
                    if (T[i].kind == K_LUMBER || T[i].pop <= 40) continue;
                    r -= T[i].pop; src = i;
                    if (r <= 0) break;
                }
            }
            int s = (upk >= 0) ? find_site_toward((float)T[src].x, (float)T[src].y, 14, 5, SITE_RIVERSIDE,
                                                  (float)PK[upk].x, (float)PK[upk].y)
                               : find_site((float)T[src].x, (float)T[src].y, 14, 5, SITE_RIVERSIDE);
            if (s >= 0 && town_index_free()) {
                int k = addtown(s % GW, s / GW, K_RIVER, 12);
                logmsg("Settlers push up the river to %s", T[k].name);
            }
        }
    }

    /* ships unload at river-mouth warehouses on the first rapids */
    if (t >= next_ware) {
        next_ware = t + 9 + frnd() * 4;
        int bp = -1, bw = -1;
        float bd = 1e9f;
        for (int w = 0; w < NWS; w++) {
            int wi = WSites[w], taken = 0;
            for (int i = 0; i < nt; i++)
                if (hypotf((float)(T[i].x - wi % GW), (float)(T[i].y - wi / GW)) < 6) { taken = 1; break; }
            if (taken) continue;
            for (int p = 0; p < nt; p++) {
                if (T[p].kind != K_PORT || T[p].pop < 60) continue;
                float d = hypotf((float)(T[p].x - wi % GW), (float)(T[p].y - wi / GW));
                if (d < bd) { bd = d; bp = p; bw = wi; }
            }
        }
        if (bp >= 0 && town_index_free()) {
            int wh = addtown(bw % GW, bw / GW, K_WAREHOUSE, 25);
            add_ship(bp, wh);
            T[wh].linked = bp + 1;
            logmsg("Ships from %s unload at %s, a river-mouth warehouse where the river turns fast",
                   T[bp].name, T[wh].name);
        }
    }

    /* prospectors: a town near a pocket strikes it, and the industrial revolution starts there */
    for (int p = 0; p < NPK; p++) {
        if (PK[p].disc) continue;
        int near = 0;
        for (int i = 0; i < nt && !near; i++)
            if (hypotf((float)(T[i].x - PK[p].x), (float)(T[i].y - PK[p].y)) <= 9) near = 1;
        if (!near) continue;
        PK[p].disc = 1;
        logmsg("Prospectors strike %s at %d,%d", PK[p].coal ? "coal" : "ore", PK[p].x, PK[p].y);
        if (!era_started) { era_started = 1; logmsg("An industrial revolution starts around the first mines"); }
        if (npd < MAXPK) { PD[npd].pk = p; PD[npd].at = t + 4; npd++; }
    }
    for (int k = npd - 1; k >= 0; k--)
        if (t >= PD[k].at) {
            build_factory(PD[k].pk);
            PD[k] = PD[--npd];
        }
}

/* ---- phases 2 and 3: the power grid, the utility that builds it, and disasters ---- */
static int par[MAXT + MAXP];
static float csup[MAXT + MAXP], cdem[MAXT + MAXP];

static int findp(int a) {
    while (par[a] != a) { par[a] = par[par[a]]; a = par[a]; }
    return a;
}
static void unite(int a, int b) { par[findp(a)] = findp(b); }
static int root_of(int n) { return findp(n); }

static void node_xy(int n, float *x, float *y) {
    if (n < MAXT) { *x = T[n].x; *y = T[n].y; }
    else { *x = PL[n - MAXT].x; *y = PL[n - MAXT].y; }
}
static int node_built(int n) { return n < MAXT || PL[n - MAXT].built; }

/* a plant's output right now: nothing while it is built-but-down, less from hydro in a drought */
static float plant_mw(int j) {
    const Plant *p = &PL[j];
    if (!p->built || gt < p->down_until) return 0;
    if (!p->coal && gt < drought_until) return p->mw * 0.6f;
    return p->mw;
}

/* connected groups over finished, uncut transmission lines */
static void solve_grid(void) {
    int N = MAXT + MAXP;
    for (int k = 0; k < N; k++) { par[k] = k; csup[k] = 0; cdem[k] = 0; }
    float df = gt < heat_until ? 1.3f : 1.0f;
    for (int i = 0; i < nt; i++) {
        float cut = (short_frac > 0.15f && (T[i].kind == K_FACTORY || T[i].kind == K_MINE)) ? 0.5f : 1.0f;  /* demand response */
        T[i].demand = (T[i].pop * 0.02f + (T[i].kind == K_FACTORY ? T[i].pop * 0.03f : 0)) * df * cut;
    }
    for (int e = 0; e < ne; e++) if (E[e].p >= 1 && !E[e].down) unite(E[e].a, E[e].b);
    for (int j = 0; j < np; j++) csup[findp(NODE_PLANT(j))] += plant_mw(j);
    for (int i = 0; i < nt; i++) cdem[findp(i)] += T[i].demand;
}

static int connect_next_town(void) {
    /* towns not on a live grid, and not already being wired */
    int pend[MAXT] = { 0 };
    for (int e = 0; e < ne; e++)
        if (E[e].p < 1 && E[e].b < MAXT) pend[E[e].b] = 1;
    float bd = 1e9f;
    int ba = -1, bb = -1;
    for (int a = 0; a < nt; a++) {
        if (pend[a] || csup[root_of(a)] > 0) continue;
        for (int n = 0; n < MAXT + np; n++) {
            if (!node_built(n) || csup[root_of(n)] <= 0) continue;
            float x, y;
            node_xy(n, &x, &y);
            float d = hypotf(T[a].x - x, T[a].y - y);
            if (d < bd) { bd = d; ba = a; bb = n; }
        }
    }
    if (ba < 0 || ne >= MAXE) return 0;
    E[ne].a = bb; E[ne].b = ba; E[ne].p = 0; E[ne].down = 0; E[ne].inter = 0; ne++;   /* from the powered node out to the town */
    if (!p2_first_linked) { p2_first_linked = 1; logmsg("First transmission line energised: towns are wired to the grid"); }
    return 1;
}

static void connect_plant(int j) {
    float bd = 1e9f;
    int bn = -1;
    float px = PL[j].x, py = PL[j].y;
    for (int n = 0; n < MAXT + np; n++) {
        if (n == NODE_PLANT(j) || !node_built(n)) continue;
        if (n < MAXT && n >= nt) continue;
        if (n >= MAXT && (n - MAXT >= np || n - MAXT == j)) continue;
        float x, y;
        node_xy(n, &x, &y);
        float d = hypotf(x - px, y - py);
        if (d < bd) { bd = d; bn = n; }
    }
    if (bn >= 0 && ne < MAXE) { E[ne].a = NODE_PLANT(j); E[ne].b = bn; E[ne].p = 0; E[ne].down = 0; E[ne].inter = 0; ne++; }
}

static int coal_site(int *ox, int *oy, int *opk) {
    /* the least-used discovered coal pocket, with a spot near it */
    int best = -1, bc = 1 << 30;
    for (int p = 0; p < NPK; p++) {
        if (!PK[p].disc || !PK[p].coal) continue;
        int cnt = 0;
        for (int j = 0; j < np; j++) if (PL[j].pocket == p) cnt++;
        if (cnt < bc) { bc = cnt; best = p; }
    }
    if (best < 0) return 0;
    for (int k = 0; k < 60; k++) {
        int x = (int)lroundf(PK[best].x + frand(-1, 1) * 4), y = (int)lroundf(PK[best].y + frand(-1, 1) * 4);
        if (x < 0 || y < 0 || x >= GW || y >= GH) continue;
        int i = y * GW + x;
        if (!Land[i] || River[i]) continue;
        int ok = 1;
        for (int j = 0; j < np && ok; j++) if (hypotf((float)(PL[j].x - x), (float)(PL[j].y - y)) < 3) ok = 0;
        if (!ok) continue;
        *ox = x; *oy = y; *opk = best;
        return 1;
    }
    return 0;
}

static int hydro_site(int *ox, int *oy) {
    for (int h = 0; h < NHy; h++) {
        int i = Hydro[h], x = i % GW, y = i / GW, ok = 1;
        for (int j = 0; j < np && ok; j++) if (hypotf((float)(PL[j].x - x), (float)(PL[j].y - y)) < 7) ok = 0;
        if (ok) { *ox = x; *oy = y; return 1; }
    }
    return 0;
}

/* the utility's planner: order plants from a forecast of demand a build time ahead, with a reserve
   margin and a cash budget. It starts building before the shortfall arrives, not after it. */
static void plan_plant(void) {
    if (np >= MAXP) return;
    float dem = 0;
    for (int i = 0; i < nt; i++) dem += T[i].demand;
    float trend = 0;                                   /* MW per second over the last 10 s */
    if (dh_n >= 6) trend = (dhist[(dh_n - 1) % 16] - dhist[(dh_n - 6) % 16]) / 10.0f;
    float fc = fmaxf(dem, dem + trend * 24.0f);        /* demand 24 s ahead: a dam takes 14 s, plus margin */
    fc_power = fc;
    float target = fc * reserve;
    float inservice = 0;
    int unbuilt = 0;
    for (int j = 0; j < np; j++) { inservice += PL[j].mw; if (!PL[j].built) unbuilt++; }
    if (np > 0 && inservice >= target) return;         /* enough capacity is in service or under way */
    if (unbuilt >= 2) return;                          /* do not over-commit capital */

    int want_hydro = (np % 2 == 1);
    for (int pass = 0; pass < 2; pass++) {
        int hydro = (pass == 0) ? want_hydro : !want_hydro;
        int x = 0, y = 0, pk = -1;
        int ok = hydro ? hydro_site(&x, &y) : coal_site(&x, &y, &pk);
        if (!ok) continue;
        float cost = hydro ? COST_HYDRO : COST_COAL;
        if (cash < cost) return;                       /* wait for the revenue */
        Plant *pl = &PL[np];
        memset(pl, 0, sizeof *pl);
        pl->x = x; pl->y = y; pl->i = y * GW + x;
        pl->coal = !hydro;
        pl->pocket = pk;
        pl->mw = hydro ? fminf(180, 30 + 0.35f * Acc[pl->i]) : 150;
        pl->buildT = hydro ? 14 : 10;
        snprintf(pl->name, sizeof pl->name, "%s %d", hydro ? "Dam" : "Coal plant", np + 1);
        np++;
        cash -= cost;
        logmsg("Utility orders %s: forecast %.0f MW in 24 s, target %.0f MW at %.2fx reserve",
               hydro ? "a hydro dam" : "a coal plant", fc, target, reserve);
        return;
    }
}

static void grow_powered(float dt) {
    /* each powered group grows its towns into its spare power, in proportion to size */
    static float want[MAXT];
    for (int r = 0; r < MAXT + MAXP; r++) {
        if (findp(r) != r) continue;
        float sup = csup[r], dem = cdem[r], spare = sup - dem;
        float total = 0;
        int members = 0;
        for (int i = 0; i < nt; i++) {
            if (root_of(i) != r) continue;
            want[i] = dt * (sup <= 0 ? 0.002f : 0.06f) * T[i].pop;
            total += want[i];
            members++;
        }
        if (!members) continue;
        if (sup <= 0) { for (int i = 0; i < nt; i++) if (root_of(i) == r) T[i].pop += want[i]; continue; }
        float budget = spare / 0.02f;                  /* people the spare megawatts can serve */
        if (budget <= 0) continue;
        float scale = total > budget ? budget / total : 1.0f;
        for (int i = 0; i < nt; i++) if (root_of(i) == r) T[i].pop += want[i] * scale;
    }
}

/* a random town of the given kind, or -1 */
static int pick_kind(int kind) {
    for (int k = 0; k < 12 && nt; k++) { int i = (int)(rnd_u32() % nt); if (T[i].kind == kind) return i; }
    return -1;
}

/* a random town with at least minpop people, or -1 */
static int pick_town(float minpop) {
    for (int k = 0; k < 12 && nt; k++) { int i = (int)(rnd_u32() % nt); if (T[i].pop >= minpop) return i; }
    return -1;
}

/* disasters, and the crews that repair the lines (phase 3) */
static void step_disasters(float dt) {
    for (int e = 0; e < ne; e++)
        if (E[e].down && gt >= E[e].repair) { E[e].down = 0; nrepairs++; logmsg("Crews restore a cut transmission line"); }
    dis_next -= dt;
    if (dis_next > 0) return;
    dis_next = 14 + frnd() * 8;
    ndis++;
    reserve = fminf(1.4f, reserve + 0.08f);            /* the utility learns: hold more reserve */
    int kind = (int)(rnd_u32() % 8);
    if (kind == 0) {
        int cut = 0;
        for (int tries = 0; tries < 60 && cut < 3; tries++) {
            int e = (int)(rnd_u32() % (ne ? ne : 1));
            if (ne && E[e].p >= 1 && !E[e].down) { E[e].down = 1; E[e].repair = gt + 12 + frnd() * 6; cut++; }
        }
        if (cut) logmsg("Storm cuts %d transmission lines", cut);
    } else if (kind == 1) {
        for (int tries = 0; tries < 30; tries++) {
            int j = (int)(rnd_u32() % (np ? np : 1));
            if (np && !PL[j].coal && PL[j].built && gt >= PL[j].down_until) {
                PL[j].down_until = gt + 25;
                logmsg("Flood takes %s offline for 25 s", PL[j].name);
                return;
            }
        }
    } else if (kind == 2) {
        drought_until = gt + 40;
        logmsg("Drought: hydro output down 40%% for 40 s");
    } else if (kind == 3) {
        heat_until = gt + 25;
        logmsg("Heatwave: demand up 30%% for 25 s");
    } else if (kind == 4) {
        for (int tries = 0; tries < 30; tries++) {
            int j = (int)(rnd_u32() % (np ? np : 1));
            if (np && PL[j].coal && PL[j].built && gt >= PL[j].down_until) {
                PL[j].down_until = gt + 15;
                logmsg("Fire at %s: offline 15 s", PL[j].name);
                return;
            }
        }
    } else if (kind == 5) {
        int tw = pick_kind(K_RIVER);
        if (tw >= 0) { T[tw].pop *= 0.7f; logmsg("Flood sweeps %s: a third of its people leave", T[tw].name); }
    } else if (kind == 6) {
        int tw = pick_kind(K_LUMBER);
        if (tw >= 0) { T[tw].pop *= 0.6f; logmsg("Wildfire burns the forest camp %s", T[tw].name); }
    } else {
        if (nt) { int tw = (int)(rnd_u32() % nt); T[tw].pop *= 0.85f; logmsg("Earthquake shakes %s", T[tw].name); }
        for (int e = 0; e < ne; e++)
            if (E[e].p >= 1 && !E[e].down) { E[e].down = 1; E[e].repair = gt + 15; break; }
    }
}

/* ---- economy: what each business makes and needs, the freight that moves goods, and prices ---- */
#define COST_BATT  160.0f           /* a battery bank, in cash */
#define COST_INTER 120.0f           /* an interconnector between two grids */
#define BATT_MWS   400.0f           /* storage that a battery adds, MW-s */

/* what a town makes and needs per second, from its kind and people; demand response trims works in shortage */
static void town_rates(int i) {
    Town *t = &T[i];
    float p = t->pop;
    float cut = (short_frac > 0.15f && (t->kind == K_FACTORY || t->kind == K_MINE)) ? 0.5f : 1.0f;
    memset(t->prod, 0, sizeof t->prod);
    memset(t->cons, 0, sizeof t->cons);
    t->cons[G_FOOD] = 0.012f * p;
    t->cons[G_PLANKS] = 0.003f * p;
    if (t->city) { t->cons[G_FOOD] *= 1.5f; t->cons[G_PLANKS] *= 1.5f; }
    switch (t->kind) {
    case K_VILLAGE: case K_PORT: t->prod[G_FOOD] = 0.010f * p; break;             /* fishing */
    case K_RIVER:   t->prod[G_FOOD] = 0.008f * p; break;
    case K_LUMBER:  t->prod[G_TIMBER] = 0.020f * p; break;
    case K_FARM:    t->prod[G_FOOD] = 0.024f * p; break;
    case K_MILL:    t->cons[G_TIMBER] = 0.020f * p; t->prod[G_PLANKS] = 0.020f * p; break;
    case K_MINE:    if (t->pocket >= 0) t->prod[PK[t->pocket].coal ? G_COAL : G_ORE] = 0.030f * p * cut; break;
    case K_FACTORY: t->cons[G_ORE] = 0.015f * p * cut; t->cons[G_COAL] = 0.015f * p * cut;
                    t->prod[G_METAL] = 0.015f * p * cut; break;
    default: break;
    }
}

/* each town draws its needs from stock, and makes its goods where the power and inputs allow;
   people leave a town that runs short of food */
static void step_econ(float dt) {
    for (int i = 0; i < nt; i++) {
        Town *t = &T[i];
        town_rates(i);
        float pw = 1.0f;                                   /* power for the works; phase 1 has no grid yet */
        if (phase >= 2) {
            int r = root_of(i);
            pw = csup[r] <= 0 ? 0.0f : fminf(1.0f, csup[r] / fmaxf(cdem[r], 0.001f));
        }
        float sat = 1.0f, fsat = 1.0f;
        for (int g = 0; g < NG; g++) {
            if (t->cons[g] <= 0) continue;
            float need = t->cons[g] * dt;
            float take = fminf(t->stk[g], need);
            t->stk[g] -= take;
            float got = need > 0 ? take / need : 1.0f;
            sat = fminf(sat, got);
            if (g == G_FOOD) fsat = got;
        }
        t->sat = fsat;
        float eff = pw * ((t->kind == K_MILL || t->kind == K_FACTORY) ? sat : 1.0f);   /* works stop when an input runs out */
        for (int g = 0; g < NG; g++)
            if (t->prod[g] > 0) t->stk[g] = fminf(400.0f, t->stk[g] + t->prod[g] * dt * eff);
        if (fsat < 0.6f) t->pop -= dt * 0.01f * t->pop * (0.6f - fsat) / 0.6f;   /* hunger drives people away */
        t->pop = fminf(t->pop, 1.5f * t->cap);
        if (t->pop < 1.0f) t->pop = 1.0f;
    }
}

static int route_between(int a, int b) {
    for (int k = 0; k < nrt; k++)
        if ((RT[k].a == a && RT[k].b == b) || (RT[k].a == b && RT[k].b == a)) return 1;
    return 0;
}

/* a straight route is only laid over land */
static int line_land(int a, int b) {
    for (int s = 0; s <= 24; s++) {
        float f = s / 24.0f;
        int x = (int)lroundf(T[a].x + (T[b].x - T[a].x) * f), y = (int)lroundf(T[a].y + (T[b].y - T[a].y) * f);
        if (!Land[y * GW + x]) return 0;
    }
    return 1;
}

/* is town b already reached by a route from some source of good g? */
static int is_served(int b, int g) {
    for (int k = 0; k < nrt; k++) {
        int o = RT[k].a == b ? RT[k].b : (RT[k].b == b ? RT[k].a : -1);
        if (o >= 0 && (T[o].prod[g] > 0 || (T[o].kind == K_WAREHOUSE && T[o].stk[g] > 0))) return 1;
    }
    return 0;
}

/* ---- surveyors ---- */
static void team_push(Team *t, float d, int c) {
    int k = t->nh++;
    t->h[k].d = d; t->h[k].c = c;
    while (k > 0) {
        int p = (k - 1) / 2;
        if (t->h[p].d <= t->h[k].d) break;
        HN tmp = t->h[p]; t->h[p] = t->h[k]; t->h[k] = tmp;
        k = p;
    }
}

static HN team_pop(Team *t) {
    HN top = t->h[0];
    t->h[0] = t->h[--t->nh];
    int k = 0;
    for (;;) {
        int l = 2 * k + 1, r = l + 1, m = k;
        if (l < t->nh && t->h[l].d < t->h[m].d) m = l;
        if (r < t->nh && t->h[r].d < t->h[m].d) m = r;
        if (m == k) break;
        HN tmp = t->h[m]; t->h[m] = t->h[k]; t->h[k] = tmp;
        k = m;
    }
    return top;
}

static void team_reset(Team *t, int start) {
    for (int i = 0; i < NCELL; i++) { t->dist[i] = 1e30f; t->par[i] = -1; t->closed[i] = 0; }
    t->nh = 0;
    t->dist[start] = 0;
    team_push(t, 0, start);
}

/* the cost of entering cell c for job jid: roads are cheap to reuse, and a cell another job has
   surveyed costs more, so surveys spread out and merge only where that is cheapest */
static float enter_cost(const Job *j, int jid, int c) {
    float base = mcost[j->mode][c];
    if (base >= 1e8f) return base;
    /* a built road, or a path another job has set out, is cheap to merge onto: traffic joins it */
    float f = (cellroad[c] || planned[c]) ? 0.3f : 1.0f;
    (void)jid;
    return base * f;
}

static void team_expand(const Job *j, int jid, Team *t, int i, int goal) {
    int x = i % GW, y = i / GW;
    /* the direction toward this team's goal: steps more than 45 degrees away from it are dropped */
    float gx = (float)(goal % GW - x), gy = (float)(goal / GW - y);
    float gl = hypotf(gx, gy);
    for (int k = 0; k < 8; k++) {
        int nx = x + DX[k], ny = y + DY[k];
        if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
        int jc = ny * GW + nx;
        if (mcost[j->mode][jc] >= 1e8f || t->closed[jc]) continue;
        if (gl > 2.0f) {
            float sx = (float)DX[k], sy = (float)DY[k];
            float cosang = (sx * gx + sy * gy) / (hypotf(sx, sy) * gl);
            if (cosang < 0.7071f) continue;
        }
        float step = 0.5f * (enter_cost(j, jid, i) + enter_cost(j, jid, jc)) * (DX[k] && DY[k] ? 1.4142f : 1.0f);
        float nd = t->dist[i] + step;
        if (nd < t->dist[jc]) { t->dist[jc] = nd; t->par[jc] = i; team_push(t, nd, jc); }
    }
}

static int free_job(void) {
    for (int k = 0; k < MAXJOB; k++) if (!JOB[k].active) return k;
    return -1;
}

static int job_uses_town(int t) {
    for (int k = 0; k < MAXJOB; k++) if (JOB[k].active && (JOB[k].a == t || JOB[k].b == t)) return 1;
    return 0;
}

static int route_surveyed(int r) {
    for (int k = 0; k < MAXJOB; k++) if (JOB[k].active && JOB[k].upg == r) return 1;
    return 0;
}

static void finish_job(int jid) {
    Job *j = &JOB[jid];
    if (j->stage == 1) for (int k = 0; k < j->len; k++) if (planned[j->path[k]]) planned[j->path[k]]--;
    j->active = 0;
    for (int i = 0; i < NCELL; i++) claim[i] &= (unsigned char)~(1u << jid);
}

static void job_start(int jid, int a, int b, int mode, int upg) {
    Job *j = &JOB[jid];
    j->active = 1; j->stage = 0; j->a = a; j->b = b; j->mode = mode; j->upg = upg;
    j->exp = 0; j->len = 0; j->budget = 0; j->build = 0; j->cost = 0;
    team_reset(&j->team[0], T[a].i);
    team_reset(&j->team[1], T[b].i);
}

/* the path where a job's two trails met: from a to the meeting cell, then on to b */
static void job_path(Job *j, int m) {
    int n0 = 0, tmp[NCELL];
    for (int c = m; c >= 0; c = j->team[0].par[c]) tmp[n0++] = c;
    for (int k = 0; k < n0; k++) j->path[k] = tmp[n0 - 1 - k];
    j->len = n0;
    for (int c = j->team[1].par[m]; c >= 0; c = j->team[1].par[c]) if (j->len < NCELL) j->path[j->len++] = c;
    j->cost = j->team[0].dist[m] + j->team[1].dist[m];
    for (int k = 0; k < j->len; k++) if (planned[j->path[k]] < 255) planned[j->path[k]]++;
}

/* the job's two teams take turns to close cells, and each closed cell is claimed for the job */
static void job_survey(int jid, float dt, float rate) {
    Job *j = &JOB[jid];
    j->budget += dt * rate;
    int side = 0;
    while (j->budget >= 1 && j->stage == 0) {
        j->budget -= 1;
        Team *t = &j->team[side];
        if (++j->exp > SURV_EXP || t->nh == 0) {
            finish_job(jid);
            if (j->exp > SURV_EXP) logmsg("Surveyors give up on the route from %s to %s: too costly to survey in full", T[j->a].name, T[j->b].name);
            else logmsg("The surveyors find no land route from %s to %s", T[j->a].name, T[j->b].name);
            return;
        }
        HN top = team_pop(t);
        if (!t->closed[top.c]) {
            t->closed[top.c] = 1;
            claim[top.c] |= (unsigned char)(1u << jid);
            if (j->team[1 - side].closed[top.c]) {
                job_path(j, top.c);
                j->stage = 1; j->build = 0;
                logmsg("Surveyors meet at %s: the route is set out, %d cells", T[j->b].name, j->len);
                return;
            }
            team_expand(j, jid, t, top.c, side == 0 ? T[j->b].i : T[j->a].i);
        }
        side ^= 1;
    }
}

/* the crews pave from both ends of the set-out path; when it is paved, the route opens */
static void job_crew(int jid, float dt) {
    Job *j = &JOB[jid];
    j->build += dt * CREW_RATE * 2.0f / fmaxf(1.0f, (float)j->len);
    if (j->build < 1) return;
    float cost = phase >= 2 ? 0.25f * j->cost : 0.0f;
    if (cash < cost || ptop + j->len > MAXPOOL) return;               /* wait for the cash and room */
    if (j->upg < 0 && nrt >= MAXR) { finish_job(jid); return; }
    cash -= cost;
    Route *r;
    if (j->upg >= 0) r = &RT[j->upg];
    else { r = &RT[nrt]; r->a = j->a; r->b = j->b; r->load = 0; r->p = frnd(); nrt++; }
    r->grade = j->mode;
    r->pofs = ptop; r->plen = j->len;
    for (int k = 0; k < j->len; k++) {
        PATHPOOL[ptop++] = j->path[k];
        if (cellroad[j->path[k]] < j->mode + 1) cellroad[j->path[k]] = (unsigned char)(j->mode + 1);
    }
    finish_job(jid);
    if (j->upg >= 0) logmsg("The crew paves %s to %s as a %s", T[j->a].name, T[j->b].name, GRADEN[j->mode]);
    else logmsg("The crew completes the road from %s to %s", T[j->a].name, T[j->b].name);
}

/* every active job advances; surveying teams share the survey rate between the jobs that are searching */
static void step_survey(float dt) {
    int searching = 0;
    for (int k = 0; k < MAXJOB; k++) if (JOB[k].active && JOB[k].stage == 0) searching++;
    float rate = searching ? SURV_RATE / searching : 0.0f;
    for (int k = 0; k < MAXJOB; k++) {
        if (!JOB[k].active) continue;
        if (JOB[k].stage == 0) job_survey(k, dt, rate);
        else job_crew(k, dt);
    }
}

/* the freight planner: a town short of a good with no route to a source of it sends surveyors to the nearest source */
static void plan_freight(void) {
    if (nrt >= MAXR || free_job() < 0) return;
    for (int b = 0; b < nt; b++)
        for (int g = 0; g < NG; g++) {
            if (T[b].cons[g] <= 0 || is_served(b, g) || job_uses_town(b)) continue;
            int best = -1;
            float bd = 80.0f;
            for (int a = 0; a < nt; a++) {
                if (a == b) continue;
                if (!(T[a].prod[g] > 0 || (T[a].kind == K_WAREHOUSE && T[a].stk[g] > 0))) continue;
                float d = hypotf((float)(T[a].x - T[b].x), (float)(T[a].y - T[b].y));
                if (d < bd && !route_between(a, b) && line_land(a, b)) { bd = d; best = a; }
            }
            if (best < 0) continue;
            int jid = free_job();
            job_start(jid, best, b, 0, -1);
            logmsg("Surveyors leave %s and %s to find a road, for %s", T[best].name, T[b].name, GOODN[g]);
            return;                                   /* one new survey per planning round */
        }
}

/* a road that traffic crowds is re-surveyed for the next grade: a highway, then rail once the third phase starts */
static void upgrade_roads(void) {
    if (phase < 2 || free_job() < 0) return;
    for (int k = 0; k < nrt; k++) {
        Route *r = &RT[k];
        int target = r->grade + 1;
        if (target > 2 || (target == 2 && phase < 3) || route_surveyed(k)) continue;
        float crowd = 0;
        for (int n = 0; n < r->plen; n++) crowd = fmaxf(crowd, cellload[PATHPOOL[r->pofs + n]]);
        if (crowd < 0.75f) continue;
        if (cash < ROAD_COST[target]) return;
        int jid = free_job();
        job_start(jid, r->a, r->b, target, k);
        logmsg("Traffic crowds %s to %s: surveyors re-route it as a %s", T[r->a].name, T[r->b].name, GRADEN[target]);
        return;
    }
}

/* goods move along each route, from a town with stock to a town that needs it, within the route's capacity */
static void step_freight(float dt) {
    memset(cellload, 0, sizeof cellload);
    for (int k = 0; k < nrt; k++)
        for (int n = 0; n < RT[k].plen; n++) cellload[PATHPOOL[RT[k].pofs + n]] += RT[k].load;
    for (int k = 0; k < nrt; k++) {
        Route *r = &RT[k];
        Town *a = &T[r->a], *b = &T[r->b];
        float cap = ROAD_CAP[r->grade] * dt, budget = cap, moved = 0;
        for (int pass = 0; pass < 2 && budget > 0; pass++) {
            Town *src = pass ? b : a, *dst = pass ? a : b;
            for (int g = 0; g < NG && budget > 0; g++) {
                if (src->stk[g] <= 10 || dst->cons[g] <= 0 || dst->stk[g] >= 30) continue;
                float m = fminf(budget, fminf(src->stk[g] - 10, 30 - dst->stk[g]));
                src->stk[g] -= m;
                dst->stk[g] += m;
                budget -= m;
                moved += m;
                cash += m * price[g] * 0.1f;
                rev_freight += m * price[g] * 0.1f;
            }
        }
        float util = cap > 0 ? moved / cap : 0.0f;
        r->load = 0.9f * r->load + 0.1f * util;
        r->p = fmodf(r->p + dt * (0.15f + 0.6f * r->load), 1.0f);
    }
}

/* how much the people near (x,y) object to a plant: their numbers against a fixed scale */
static float opposition(int x, int y) {
    float p = 0;
    for (int i = 0; i < nt; i++)
        if (hypotf((float)(T[i].x - x), (float)(T[i].y - y)) <= 14) p += T[i].pop;
    return fminf(1.0f, p / 400.0f);
}

/* the businesses plan ahead: each forecasts its need 24 s out from the trend of the last round, and
   opens a works before the shortage arrives */
static void plan_business(void) {
    static float pf_food, pf_planks, pf_ore;      /* the needs at the last round, for the trend */
    static int pf_set;
    float food_need = 0, food_sup = 0, pl_need = 0, pl_sup = 0, ore_need = 0, ore_sup = 0, timber_sup = 0;
    int nfarm = 0, nmill = 0;
    for (int i = 0; i < nt; i++) {
        const Town *t = &T[i];
        food_need += t->cons[G_FOOD];  food_sup += t->prod[G_FOOD];
        pl_need += t->cons[G_PLANKS];  pl_sup += t->prod[G_PLANKS];
        ore_need += t->cons[G_ORE] + t->cons[G_COAL];
        ore_sup += t->prod[G_ORE] + t->prod[G_COAL];
        timber_sup += t->prod[G_TIMBER];
        if (t->kind == K_FARM) nfarm++;
        if (t->kind == K_MILL) nmill++;
    }
    float tr = pf_set ? 6.0f : 0.0f;              /* a 4 s round: the trend per second, times 24 s */
    fc_food = fmaxf(food_need, food_need + (food_need - pf_food) * tr) * 1.1f;
    fc_planks = fmaxf(pl_need, pl_need + (pl_need - pf_planks) * tr) * 1.1f;
    fc_ore = fmaxf(ore_need, ore_need + (ore_need - pf_ore) * tr) * 1.1f;
    pf_food = food_need; pf_planks = pl_need; pf_ore = ore_need; pf_set = 1;

    /* mines: one on each discovered pocket, while the works need more coal and ore than are mined */
    if (ore_sup < fc_ore) {
        for (int p = 0; p < NPK; p++) {
            if (!PK[p].disc) continue;
            int has = 0;
            for (int i = 0; i < nt; i++) if (T[i].kind == K_MINE && T[i].pocket == p) has = 1;
            if (has) continue;
            int s = find_site((float)PK[p].x, (float)PK[p].y, 3, 2, SITE_ANY);
            if (s >= 0 && town_index_free()) {
                int k = addtown(s % GW, s / GW, K_MINE, 14);
                T[k].pocket = p;
                logmsg("Miners open %s on the %s pocket: ore and coal forecast %.1f/s", T[k].name,
                       PK[p].coal ? "coal" : "ore", fc_ore);
            }
            break;
        }
    }

    /* farms on flat land, while the forecast food need is more than the farms and fishing supply */
    if (food_sup < fc_food && nfarm < 10) {
        int src = pick_town(30);
        int s = src >= 0 ? find_site((float)T[src].x, (float)T[src].y, 16, 5, SITE_FARM) : -1;
        if (s >= 0 && town_index_free()) {
            int k = addtown(s % GW, s / GW, K_FARM, 16);
            logmsg("Farmers clear flat land at %s: food forecast %.1f/s, supply %.1f/s", T[k].name, fc_food, food_sup);
        }
    }

    /* sawmills in the forests, beside a camp with timber to cut */
    if (timber_sup > 0.2f && pl_sup < fc_planks && nmill < 4) {
        for (int i = 0; i < nt; i++) {
            if (T[i].kind != K_LUMBER || T[i].pop < 30) continue;
            int near = 0;
            for (int j = 0; j < nt; j++)
                if (T[j].kind == K_MILL && hypotf((float)(T[j].x - T[i].x), (float)(T[j].y - T[i].y)) < 12) near = 1;
            if (near) continue;
            int s = find_site((float)T[i].x, (float)T[i].y, 8, 4, SITE_FOREST);
            if (s >= 0 && town_index_free()) {
                int k = addtown(s % GW, s / GW, K_MILL, 14);
                logmsg("A sawmill opens at %s to turn timber from %s into planks", T[k].name, T[i].name);
            }
            break;
        }
    }

    /* the smoke of coal plants and works, and the opinion that answers it */
    smoke = 0;
    for (int j = 0; j < np; j++) if (PL[j].built && PL[j].coal) smoke += 1.0f;
    for (int i = 0; i < nt; i++) {
        if (T[i].kind == K_FACTORY) smoke += 0.6f;
        if (T[i].kind == K_MINE) smoke += 0.25f;
    }
    opinion = 100.0f * fmaxf(0.0f, 1.0f - smoke / (2.0f + nt * 0.25f));
    (void)nfarm;
}

/* the capital is the biggest town once it has 420 people; its bank lends to a utility short of cash */
static void plan_city(void) {
    if (city_town < 0) {
        int best = -1;
        for (int i = 0; i < nt; i++) if (T[i].pop >= 420 && (best < 0 || T[i].pop > T[best].pop)) best = i;
        if (best >= 0) {
            city_town = best;
            T[best].city = 1;
            T[best].cap = fmaxf(T[best].cap, 900);
            loan_cap = 600;
            logmsg("%s becomes the capital; its bank will lend to the utility", T[best].name);
        }
    }
    if (city_town < 0) return;
    if (loan > 0) loan *= 1.02f;                  /* interest, per round */
    if (phase >= 2 && cash < 150 && loan < loan_cap) {
        float take = fminf(loan_cap - loan, 200.0f);
        loan += take;
        cash += take;
        logmsg("The bank lends %.0f to the utility", take);
    }
    if (cash > 400 && loan > 0) {
        float r = fminf(loan, 40.0f);
        loan -= r;
        cash -= r;
    }
}

/* shipping: a warehouse short of cargo gets a ship from the port that feeds it, two sailing at most */
static void plan_shipping(void) {
    for (int w = 0; w < nt; w++) {
        if (T[w].kind != K_WAREHOUSE || T[w].linked < 1) continue;
        int active = 0;
        for (int k = 0; k < MAXS; k++) if (SH[k].active && SH[k].wh == w) active++;
        float stock = T[w].stk[G_FOOD] + T[w].stk[G_PLANKS] + T[w].stk[G_METAL];
        if (stock < 90 && active < 2) add_ship(T[w].linked - 1, w);
    }
}

/* the utility's storage and links: batteries against a stressed reserve margin, and interconnectors
   that join a grid with spare power to one that is short */
static void plan_power(void) {
    if (phase < 2) return;
    if (nbatt < MAXBATT && np < MAXP && cash >= COST_BATT && reserve > 1.2f) {
        int tw = -1;
        for (int i = 0; i < nt; i++) if (csup[root_of(i)] > 0 && (tw < 0 || T[i].pop > T[tw].pop)) tw = i;
        int s = tw >= 0 ? find_site((float)T[tw].x, (float)T[tw].y, 3, 1, SITE_ANY) : -1;
        if (s >= 0) {
            Plant *pl = &PL[np];
            memset(pl, 0, sizeof *pl);
            pl->x = s % GW; pl->y = s / GW; pl->i = s; pl->pocket = -1;
            pl->battery = 1; pl->buildT = 8;
            snprintf(pl->name, sizeof pl->name, "Battery %d", nbatt + 1);
            np++; nbatt++;
            cash -= COST_BATT;
            logmsg("The utility orders a battery at %s: storage against the reserve margin", T[tw].name);
        }
    }
    if (ne >= MAXE || cash < COST_INTER) return;
    for (int e = 0; e < ne; e++) if (E[e].inter && E[e].p < 1) return;      /* one line at a time */
    int surplus = -1, shortg = -1;
    for (int r = 0; r < MAXT + MAXP; r++) {
        if (findp(r) != r || csup[r] <= 0) continue;
        if (csup[r] > cdem[r] && surplus < 0) surplus = r;
        if (cdem[r] > csup[r] && shortg < 0) shortg = r;
    }
    if (surplus < 0 || shortg < 0 || surplus == shortg) return;
    int ta = -1, tb = -1;
    float bd = 1e9f;
    for (int a = 0; a < nt; a++) {
        if (root_of(a) != surplus) continue;
        for (int b = 0; b < nt; b++) {
            if (root_of(b) != shortg) continue;
            float d = hypotf((float)(T[a].x - T[b].x), (float)(T[a].y - T[b].y));
            if (d < bd) { bd = d; ta = a; tb = b; }
        }
    }
    if (ta < 0) return;
    E[ne].a = ta; E[ne].b = tb; E[ne].p = 0; E[ne].down = 0; E[ne].inter = 1; ne++;
    cash -= COST_INTER;
    ninter++;
    logmsg("An interconnector joins %s and %s: spare power flows to the short grid", T[ta].name, T[tb].name);
}

/* batteries take the surplus of every grid and give it back into the shortfall, from one pooled store */
static void dispatch_storage(float dt) {
    float surplus = 0, deficit = 0;
    for (int r = 0; r < MAXT + MAXP; r++) {
        if (findp(r) != r) continue;
        float d = csup[r] - cdem[r];
        if (d > 0) surplus += d; else deficit -= d;
    }
    float ch = fminf(surplus * dt, batt_cap - batt_store);
    batt_store += ch;
    float dis = fminf(deficit * dt, batt_store);
    batt_store -= dis;
    unserved_mws -= dis;                           /* stored energy covers part of the shortfall */
    cash += 0.1f * dis;
}

/* each good's price follows demand against stock, and drifts toward its balance point */
static void step_prices(float dt) {
    for (int g = 0; g < NG; g++) {
        float S = 0, D = 0;
        for (int i = 0; i < nt; i++) { S += T[i].stk[g]; D += T[i].cons[g]; }
        float ratio = (D + 0.3f) / (S / 40.0f + 0.3f);
        float target = GOODBASE[g] * fminf(4.0f, fmaxf(0.25f, ratio));
        price[g] += (target - price[g]) * fminf(1.0f, dt * 0.2f);
    }
}

static void step_p2(float dt) {
    solve_grid();

    /* the utility samples total demand every 2 s, and its reserve margin relaxes back over time */
    dh_timer -= dt;
    if (dh_timer <= 0) {
        dh_timer = 2;
        float tot = 0;
        for (int i = 0; i < nt; i++) tot += T[i].demand;
        dhist[dh_n % 16] = tot;
        dh_n++;
    }
    reserve = fmaxf(1.15f, reserve - dt * 0.002f);

    /* construction: every plant under way advances on its own, and comes online when finished */
    for (int j = 0; j < np; j++) {
        Plant *pl = &PL[j];
        if (pl->built) continue;
        if (gt < pl->obj_until) continue;                  /* residents' objections hold the works */
        if (pl->coal && !pl->objected && pl->prog > 0.3f && opposition(pl->x, pl->y) > 0.6f) {
            pl->objected = 1;
            pl->obj_until = gt + 25;
            logmsg("Residents near %s object to the smoke: work waits 25 s", pl->name);
            continue;
        }
        pl->prog += dt / pl->buildT;
        if (pl->prog >= 1) {
            pl->built = 1;
            if (pl->battery) { batt_cap += BATT_MWS; logmsg("%s online: storage +%.0f MW-s", pl->name, BATT_MWS); }
            else logmsg("%s online: +%.0f MW", pl->name, pl->mw);
            connect_plant(j);
        }
    }
    p2_plan_t -= dt;
    if (p2_plan_t <= 0) { p2_plan_t = 2; plan_plant(); }

    /* transmission: wire one unpowered town at a time */
    p2_line_t -= dt;
    if (p2_line_t <= 0) p2_line_t = connect_next_town() ? 1.2f : 2.0f;

    solve_grid();
    grow_powered(dt);

    /* the utility sells what it serves; the rest is unserved */
    float served = 0, short_mw = 0;
    for (int r = 0; r < MAXT + MAXP; r++) {
        if (findp(r) != r) continue;
        served += fminf(csup[r], cdem[r]);
        short_mw += fmaxf(0, cdem[r] - csup[r]);
    }
    cash += dt * 0.1f * served;
    unserved_mws += dt * short_mw;
    float dem_all = 0;
    for (int i = 0; i < nt; i++) dem_all += T[i].demand;
    short_frac = dem_all > 0 ? short_mw / dem_all : 0;
    dispatch_storage(dt);
}

/* ---- animation ---- */
static void step_anim(float dt) {
    for (int k = 0; k < MAXS; k++) {
        Ship *s = &SH[k];
        if (!s->active) continue;
        s->p += dt / 10;
        if (s->p >= 1) {
            s->active = 0;
            add_wagons(s->wh);
            T[s->wh].stk[G_FOOD] = fminf(400.0f, T[s->wh].stk[G_FOOD] + 60.0f);       /* a cargo of food and planks */
            T[s->wh].stk[G_PLANKS] = fminf(400.0f, T[s->wh].stk[G_PLANKS] + 30.0f);
        }
    }
    for (int k = 0; k < MAXG; k++) {
        Wagon *w = &WG[k];
        if (!w->active) continue;
        w->p += dt / 7;
        if (w->p >= 1) w->active = 0;
    }
    for (int k = 0; k < ntm; k++) TM[k].p = fminf(1, TM[k].p + dt / 8);
    for (int k = 0; k < ne; k++) E[k].p = fminf(1, E[k].p + dt / 1.5f);
}

/* point along a polyline of cells, f in 0..1 */
static void poly_point(const int *xs, const int *ys, int n, float f, float *ox, float *oy) {
    if (n < 2) { *ox = xs[0]; *oy = ys[0]; return; }
    float total = 0;
    for (int k = 1; k < n; k++) total += hypotf((float)(xs[k] - xs[k - 1]), (float)(ys[k] - ys[k - 1]));
    if (total <= 0) { *ox = xs[0]; *oy = ys[0]; return; }
    float target = fminf(1, fmaxf(0, f)) * total;
    for (int k = 1; k < n; k++) {
        float L = hypotf((float)(xs[k] - xs[k - 1]), (float)(ys[k] - ys[k - 1]));
        if (target <= L || k == n - 1) {
            float u = L > 0 ? target / L : 0;
            *ox = xs[k - 1] + (xs[k] - xs[k - 1]) * u;
            *oy = ys[k - 1] + (ys[k] - ys[k - 1]) * u;
            return;
        }
        target -= L;
    }
    *ox = xs[n - 1]; *oy = ys[n - 1];
}

static void check_stage(void) {
    int want = 0, built = 0, powered = 1, any = 0;
    for (int i = 0; i < nt; i++) {
        any = 1;
        if (T[i].kind == K_PORT) want = fmaxf(want, 1);
        if (T[i].shipyard) want = fmaxf(want, 2);
        if (T[i].kind == K_RIVER) want = fmaxf(want, 3);
        if (T[i].kind == K_WAREHOUSE) want = fmaxf(want, 4);
        if (T[i].kind == K_FACTORY) want = fmaxf(want, 5);
        if (phase == 2 && csup[root_of(i)] <= 0) powered = 0;
    }
    for (int j = 0; j < np; j++) if (PL[j].built) built = 1;
    if (built) want = fmaxf(want, 6);
    if (phase == 2 && any && powered && built) want = fmaxf(want, 7);
    for (int k = 0; k < nrt; k++) if (RT[k].grade >= 1) want = fmaxf(want, 8);
    if (city_town >= 0) want = fmaxf(want, 9);
    if (phase == 3) want = fmaxf(want, NSTAGES - 1);
    while (stage < want) {
        stage++;
        logmsg("Advancement: %s", STAGES[stage]);
    }
}

/* ---- scene interface ---- */

static void grid_init(unsigned int seed) {
    run_seed = seed;
    rs = seed * 2654435761u + 0x9e3779b9u;
    if (!rs) rs = 1;
    for (int k = 0; k < 4; k++) rnd_u32();
    generate_map();
    build_pixels();
    init_run_state();
    for (int p = 0; p < NPK; p++) PK[p].disc = 0;

    /* three fishing villages on the coast, well apart */
    int starts[3], ns0 = 0;
    for (int tries = 0; tries < 4000 && ns0 < 3; tries++) {
        int i = (int)(rnd_u32() % NCELL);
        if (!Land[i] || DSea[i] != 1) continue;
        int x = i % GW, y = i / GW, ok = 1;
        for (int k = 0; k < ns0 && ok; k++) if (hypotf((float)(starts[k] % GW - x), (float)(starts[k] / GW - y)) <= 25) ok = 0;
        if (ok) starts[ns0++] = i;
    }
    for (int k = 0; k < ns0; k++) addtown(starts[k] % GW, starts[k] / GW, K_VILLAGE, 20);
    logmsg("Seed %u: %d fishing villages on the coast. Pre-population begins.", seed, ns0);
    logmsg("Map: %d river cells reach the sea, %d warehouse sites, %d dam sites, %d ore/coal pockets",
           NRiver, NWS, NHy, NPK);
}

static void grid_update(float dt) {
    if (done) return;
    gt += dt;
    step_anim(dt);
    step_survey(dt);
    step_econ(dt);
    step_freight(dt);
    step_prices(dt);
    fr_timer -= dt;
    if (fr_timer <= 0) { fr_timer = 3; plan_freight(); upgrade_roads(); }
    biz_timer -= dt;
    if (biz_timer <= 0) { biz_timer = 4; plan_business(); plan_city(); plan_shipping(); plan_power(); }
    if (phase == 1) {
        step_p1(dt);
        if (gt >= P1_LEN) {
            phase = 2;
            cash = 350;                               /* the utility's opening capital */
            logmsg("Pre-population ends at year %d. The utility starts: coal plants, dams, then the grid.", year);
        }
    } else if (phase == 2) {
        step_p2(dt);
        if (gt >= P1_LEN + P2_LEN) {
            phase = 3;
            dis_next = 8;
            logmsg("Stage 9: the country keeps growing while disasters test the grid");
        }
    } else {
        step_p1(dt);                                  /* expansion goes on */
        step_p2(dt);
        step_disasters(dt);
        if (gt >= P1_LEN + P2_LEN + P3_LEN) {
            done = 1;
            int powered = 0;
            float pop = 0, sup = 0;
            for (int i = 0; i < nt; i++) { pop += T[i].pop; if (csup[root_of(i)] > 0) powered++; }
            for (int j = 0; j < np; j++) sup += plant_mw(j);
            logmsg("Test complete: %d disasters, %d lines repaired, %.0f MW-s unserved. %d towns, %d powered, population %.0f.",
                   ndis, nrepairs, unserved_mws, nt, powered, pop);
        }
    }
    check_stage();
}

/* one row of the panel: a colour swatch (circle, or square for works), a label and a count */
static void panel_cell(int x, int w, int y, int fs, Color sw, int square, const char *label, int count) {
    int half = fs / 3, cx = x + half, cy = y + fs / 2;
    if (square) DrawRectangle(cx - half, cy - half, 2 * half, 2 * half, sw);
    else DrawCircle(cx, cy, (float)half, sw);
    int f = fs * 3 / 4;
    DrawText(label, x + 2 * half + 6, y + (fs - f) / 2, f, (Color){ 220, 228, 236, 255 });
    const char *c = TextFormat("%d", count);
    DrawText(c, x + w - MeasureText(c, f), y + (fs - f) / 2, f, WHITE);
}

static int panel_row(int x, int w, int y, int fs, Color sw, int square, const char *label, int count) {
    panel_cell(x, w, y, fs, sw, square, label, count);
    return y + fs * 5 / 4;
}

/* two counts side by side, so the towns and the works fit in a short panel */
static int panel_pair(int x, int w, int y, int fs, Color s1, const char *l1, int n1, Color s2, const char *l2, int n2) {
    int half = w / 2;
    panel_cell(x, half - 4, y, fs, s1, 0, l1, n1);
    panel_cell(x + half + 4, w - half - 4, y, fs, s2, 0, l2, n2);
    return y + fs * 5 / 4;
}

/* a planning heading: what a business forecasts, and what it shows for it */
static int plan_line(int x, int y, int fs, const char *head, const char *body) {
    int f = fs * 3 / 4;
    DrawText(head, x, y, f, (Color){ 255, 214, 120, 255 });
    DrawText(body, x + MeasureText(head, f) + 6, y, f, (Color){ 200, 210, 220, 255 });
    return y + fs * 5 / 4;
}

/* the right-hand panel: the phase and stage, population, towns and works, the planners' forecasts,
   the grid in phase 2, and the disasters in phase 3 */
static void draw_panel(int x0, int pw, int H) {
    int fs = H / 44, pad = fs * 3 / 4;
    int x = x0 + pad, w = pw - 2 * pad;
    Color grey = { 159, 176, 192, 255 }, rule = { 40, 70, 100, 255 }, gold = { 255, 214, 120, 255 };
    DrawRectangle(x0, 0, pw, H, (Color){ 6, 10, 16, 236 });
    DrawRectangle(x0, 0, 2, H, rule);

    int y = pad;
    float p0 = phase == 1 ? 0 : (phase == 2 ? P1_LEN : P1_LEN + P2_LEN);
    float plen = phase == 1 ? P1_LEN : (phase == 2 ? P2_LEN : P3_LEN);
    DrawText(phase == 1 ? "Pre-population" : phase == 2 ? "Power grid" : (done ? "Test complete" : "Resilience test"),
             x, y, fs, WHITE);
    y += fs + 2;
    DrawText(phase == 1 ? TextFormat("year %d", year) : TextFormat("+%.0f s", gt - p0), x, y, fs * 3 / 4, grey);
    y += fs * 3 / 4 + 4;
    float frac = fminf(1.0f, (gt - p0) / plen);
    DrawRectangle(x, y, w, 5, (Color){ 28, 38, 50, 255 });
    DrawRectangle(x, y, (int)(w * frac), 5, (Color){ 74, 163, 255, 255 });
    y += 5 + pad / 2;
    DrawText(TextFormat("Stage %d of %d", stage + 1, NSTAGES), x, y, fs * 3 / 4, gold);
    y += fs * 3 / 4 + 2;
    DrawText(STAGES[stage], x, y, fs * 4 / 5, WHITE);
    y += fs + pad / 2;
    DrawRectangle(x, y, w, 1, rule);
    y += pad / 2;

    /* population, with the smoke and opinion that the works bring */
    float pop = 0;
    for (int i = 0; i < nt; i++) pop += T[i].pop;
    DrawText("Population", x, y, fs * 3 / 4, grey);
    y += fs * 3 / 4 + 2;
    DrawText(TextFormat("%d", (int)pop), x, y, fs * 3 / 2, WHITE);
    DrawText(TextFormat("smoke %.1f  opinion %.0f%%", smoke, opinion), x + w / 2, y + fs / 2, fs * 3 / 4, grey);
    y += fs * 3 / 2 + pad / 2;
    DrawRectangle(x, y, w, 1, rule);
    y += pad / 2;

    /* towns and works, two to a row, each in the colour it is drawn in */
    int nvill = 0, nport = 0, nyard = 0, nlum = 0, nriv = 0, nwh = 0, nfac = 0, nmin = 0, nfar = 0, nmil = 0;
    for (int i = 0; i < nt; i++) {
        switch (T[i].kind) {
        case K_VILLAGE: nvill++; break;
        case K_PORT: if (T[i].shipyard) nyard++; else nport++; break;
        case K_LUMBER: nlum++; break;
        case K_RIVER: nriv++; break;
        case K_WAREHOUSE: nwh++; break;
        case K_FACTORY: nfac++; break;
        case K_MINE: nmin++; break;
        case K_FARM: nfar++; break;
        case K_MILL: nmil++; break;
        }
    }
    y = panel_pair(x, w, y, fs, (Color){ 255, 224, 138, 255 }, "Villages", nvill, (Color){ 255, 159, 67, 255 }, "Ports", nport);
    y = panel_pair(x, w, y, fs, (Color){ 255, 107, 107, 255 }, "Shipyards", nyard, (Color){ 63, 191, 95, 255 }, "Forest camps", nlum);
    y = panel_pair(x, w, y, fs, (Color){ 155, 231, 255, 255 }, "River towns", nriv, (Color){ 199, 125, 255, 255 }, "Warehouses", nwh);
    y = panel_pair(x, w, y, fs, (Color){ 255, 77, 109, 255 }, "Foundries", nfac, (Color){ 196, 148, 96, 255 }, "Mines", nmin);
    y = panel_pair(x, w, y, fs, (Color){ 150, 230, 90, 255 }, "Farms", nfar, (Color){ 100, 210, 180, 255 }, "Mills", nmil);
    if (city_town >= 0) {
        DrawText(TextFormat("capital: %s", T[city_town].name), x, y, fs * 3 / 4, (Color){ 255, 215, 0, 255 });
        y += fs * 5 / 4;
    }
    DrawRectangle(x, y, w, 1, rule);
    y += pad / 2;

    /* the planners' headings: each business's forecast, and what it has to show for it */
    float food_sup = 0, planks_sup = 0, ore_sup = 0, wh_stock = 0, sup = 0;
    int nships = 0, nr[3] = { 0, 0, 0 };
    for (int i = 0; i < nt; i++) {
        food_sup += T[i].prod[G_FOOD];
        planks_sup += T[i].prod[G_PLANKS];
        ore_sup += T[i].prod[G_ORE] + T[i].prod[G_COAL];
        if (T[i].kind == K_WAREHOUSE) wh_stock += T[i].stk[G_FOOD] + T[i].stk[G_PLANKS] + T[i].stk[G_METAL];
    }
    for (int k = 0; k < MAXS; k++) if (SH[k].active) nships++;
    for (int k = 0; k < nrt; k++) nr[RT[k].grade]++;
    for (int j = 0; j < np; j++) if (PL[j].built) sup += plant_mw(j);
    DrawText("Plans and forecasts", x, y, fs * 3 / 4, grey);
    y += fs * 3 / 4 + 3;
    if (phase >= 2) y = plan_line(x, y, fs, "Utility", TextFormat("forecast %.0f MW, supply %.0f MW", fc_power, sup));
    y = plan_line(x, y, fs, "Mines", TextFormat("need %.1f/s, supply %.1f/s", fc_ore, ore_sup));
    y = plan_line(x, y, fs, "Farms", TextFormat("need %.1f/s, supply %.1f/s", fc_food, food_sup));
    y = plan_line(x, y, fs, "Mills", TextFormat("planks need %.2f/s, made %.2f/s", fc_planks, planks_sup));
    y = plan_line(x, y, fs, "Shipping", TextFormat("%d sailing, stock %.0f", nships, wh_stock));
    y = plan_line(x, y, fs, "Roads", TextFormat("%d/%d/%d road/hwy/rail, freight %.0f", nr[0], nr[1], nr[2], rev_freight));
    if (city_town >= 0) y = plan_line(x, y, fs, "Bank", TextFormat("loans %.0f of %.0f", loan, loan_cap));
    if (phase >= 2) y = plan_line(x, y, fs, "Prices", TextFormat("food %.1f  planks %.1f  metal %.1f", price[G_FOOD], price[G_PLANKS], price[G_METAL]));

    /* the grid, in phase 2 and after */
    if (phase >= 2) {
        DrawRectangle(x, y, w, 1, rule);
        y += pad / 2;
        int ncoal = 0, nhyd = 0, nbuilt = 0, nback = 0, nbatb = 0, powered = 0;
        float dem = 0;
        for (int j = 0; j < np; j++) {
            if (PL[j].battery) { if (PL[j].built) nbatb++; continue; }
            if (PL[j].coal) ncoal++; else nhyd++;
            if (PL[j].built) nbuilt++; else nback++;
        }
        for (int i = 0; i < nt; i++) { dem += T[i].demand; if (csup[root_of(i)] > 0) powered++; }
        DrawText("Utility grid", x, y, fs * 3 / 4, grey);
        y += fs * 3 / 4 + 3;
        y = panel_pair(x, w, y, fs, (Color){ 255, 210, 63, 255 }, "Coal plants", ncoal, (Color){ 56, 225, 255, 255 }, "Hydro dams", nhyd);
        y = panel_pair(x, w, y, fs, WHITE, "Online", nbuilt, (Color){ 120, 120, 120, 255 }, "Building", nback);
        y = panel_pair(x, w, y, fs, (Color){ 120, 255, 160, 255 }, "Batteries", nbatb, (Color){ 120, 255, 200, 255 }, "Interconnects", ninter);
        y = panel_row(x, w, y, fs, WHITE, 0, "Towns powered", powered);
        DrawText(TextFormat("supply %.0f MW  demand %.0f MW", sup, dem), x, y, fs * 3 / 4, (Color){ 255, 210, 63, 255 });
        y += fs * 5 / 4;
        DrawText(TextFormat("cash %.0f  reserve %.2fx  store %.0f", cash, reserve, batt_store), x, y, fs * 3 / 4, grey);
        y += fs * 5 / 4;
    }

    /* the disasters, in phase 3 and after */
    if (phase == 3 || done) {
        DrawRectangle(x, y, w, 1, rule);
        y += pad / 2;
        int cut = 0;
        for (int e = 0; e < ne; e++) if (E[e].down) cut++;
        y = panel_pair(x, w, y, fs, (Color){ 255, 80, 80, 255 }, "Disasters", ndis, (Color){ 120, 220, 140, 255 }, "Repaired", nrepairs);
        DrawText(TextFormat("lines down %d   unserved %.0f MW-s", cut, unserved_mws), x, y, fs * 3 / 4, (Color){ 255, 120, 120, 255 });
        y += fs * 5 / 4;
        if (gt < drought_until) { DrawText("drought: hydro -40%", x, y, fs * 3 / 4, (Color){ 255, 170, 80, 255 }); y += fs * 5 / 4; }
        if (gt < heat_until) { DrawText("heatwave: demand +30%", x, y, fs * 3 / 4, (Color){ 255, 170, 80, 255 }); y += fs * 5 / 4; }
    }
}

static void draw_grid(float t) {
    (void)t;
    int W = GetScreenWidth(), H = GetScreenHeight();
    int PW = (int)fminf(340.0f, fmaxf(220.0f, W * 0.2f));   /* right-hand panel */
    int MW = W - PW;
    float cell = fminf((float)MW / GW, (float)H / GH);
    float ox = (MW - GW * cell) * 0.5f, oy = (H - GH * cell) * 0.5f;
    float ks = cell / 6.0f;                       /* scale for sizes drawn in the 6 px reference */

    DrawTexturePro(MapTex, (Rectangle){ 0, 0, TW, TH }, (Rectangle){ ox, oy, GW * cell, GH * cell },
                   (Vector2){ 0, 0 }, 0, WHITE);
#define CX(x) (ox + ((x) + 0.5f) * cell)
#define CY(y) (oy + ((y) + 0.5f) * cell)

    /* ore and coal pockets */
    for (int p = 0; p < NPK; p++) {
        float x = CX(PK[p].x), y = CY(PK[p].y);
        if (PK[p].disc) {
            DrawCircleV((Vector2){ x, y }, 6 * ks, PK[p].coal ? (Color){ 17, 17, 17, 255 } : (Color){ 210, 105, 30, 255 });
            DrawCircleLinesV((Vector2){ x, y }, 6 * ks, WHITE);
        } else {
            DrawCircleV((Vector2){ x, y }, 3.5f * ks, PK[p].coal ? (Color){ 0, 0, 0, 90 } : (Color){ 210, 105, 30, 90 });
        }
    }

    /* timber routes */
    for (int k = 0; k < ntm; k++) {
        float ax = CX(T[TM[k].from].x), ay = CY(T[TM[k].from].y);
        float bx = CX(T[TM[k].to].x), by = CY(T[TM[k].to].y);
        DrawLineEx((Vector2){ ax, ay }, (Vector2){ ax + (bx - ax) * TM[k].p, ay + (by - ay) * TM[k].p },
                   1.4f * ks, (Color){ 160, 112, 58, 255 });
    }

    /* roads, highways and rail: freight routes along their surveyed paths, with goods moving along them */
    static int PX[NCELL], PY[NCELL];
    for (int k = 0; k < nrt; k++) {
        const Route *r = &RT[k];
        if (r->plen < 2) continue;
        Color c = r->grade == 0 ? (Color){ 150, 150, 150, 170 } : r->grade == 1 ? (Color){ 255, 170, 80, 220 } : (Color){ 235, 235, 235, 240 };
        float w = (r->grade == 0 ? 1.0f : r->grade == 1 ? 2.2f : 2.8f) * ks;
        for (int n = 0; n < r->plen; n++) { PX[n] = PATHPOOL[r->pofs + n] % GW; PY[n] = PATHPOOL[r->pofs + n] / GW; }
        for (int n = 1; n < r->plen; n++)
            DrawLineEx((Vector2){ CX(PX[n - 1]), CY(PY[n - 1]) }, (Vector2){ CX(PX[n]), CY(PY[n]) }, w, c);
        if (r->grade == 2)
            for (int n = 1; n < r->plen; n++)
                DrawLineEx((Vector2){ CX(PX[n - 1]), CY(PY[n - 1]) }, (Vector2){ CX(PX[n]), CY(PY[n]) }, 0.8f * ks, (Color){ 30, 30, 30, 255 });
        if (r->load > 0.05f) {
            float qx, qy;
            poly_point(PX, PY, r->plen, r->p, &qx, &qy);
            DrawCircleV((Vector2){ CX(qx), CY(qy) }, 1.8f * ks, (Color){ 255, 255, 255, 230 });
        }
    }

    /* surveyors: each job's teams leave dotted trails; once they meet, the path is solid white, and the
       crews paint it in the route's colour from both ends until it is paved */
    for (int k = 0; k < MAXJOB; k++) {
        const Job *j = &JOB[k];
        if (!j->active) continue;
        if (j->stage == 0) {
            for (int side = 0; side < 2; side++) {
                Color c = side == 0 ? (Color){ 255, 170, 80, 150 } : (Color){ 120, 220, 255, 150 };
                const Team *t = &j->team[side];
                for (int i = 0; i < NCELL; i++) {
                    if (!t->closed[i] || t->par[i] < 0 || ((i % GW + i / GW) & 1)) continue;   /* every other cell: dotted */
                    int p = t->par[i];
                    DrawLineEx((Vector2){ CX(i % GW), CY(i / GW) }, (Vector2){ CX(p % GW), CY(p / GW) }, 0.8f * ks, c);
                }
            }
        } else {
            for (int n = 0; n < j->len; n++) { PX[n] = j->path[n] % GW; PY[n] = j->path[n] / GW; }
            for (int n = 1; n < j->len; n++)
                DrawLineEx((Vector2){ CX(PX[n - 1]), CY(PY[n - 1]) }, (Vector2){ CX(PX[n]), CY(PY[n]) }, 1.4f * ks, WHITE);
            Color paint = j->mode == 0 ? (Color){ 170, 170, 170, 255 } : j->mode == 1 ? (Color){ 255, 170, 80, 255 } : (Color){ 235, 235, 235, 255 };
            int half = (int)(j->build * j->len / 2);
            for (int n = 1; n <= half && n < j->len; n++)
                DrawLineEx((Vector2){ CX(PX[n - 1]), CY(PY[n - 1]) }, (Vector2){ CX(PX[n]), CY(PY[n]) }, 2.2f * ks, paint);
            for (int n = j->len - 1; n > 0 && n >= j->len - half; n--)
                DrawLineEx((Vector2){ CX(PX[n - 1]), CY(PY[n - 1]) }, (Vector2){ CX(PX[n]), CY(PY[n]) }, 2.2f * ks, paint);
        }
    }

    /* ships on their routes */
    for (int k = 0; k < MAXS; k++) {
        Ship *s = &SH[k];
        if (!s->active) continue;
        for (int n = 1; n < s->n; n++)
            DrawLineEx((Vector2){ CX(s->px[n - 1]), CY(s->py[n - 1]) }, (Vector2){ CX(s->px[n]), CY(s->py[n]) },
                       1, (Color){ 255, 255, 255, 60 });
        float qx, qy;
        poly_point(s->px, s->py, s->n, s->p, &qx, &qy);
        DrawCircleV((Vector2){ CX(qx), CY(qy) }, 3 * ks, WHITE);
    }

    /* wagons leaving the warehouses */
    for (int k = 0; k < MAXG; k++) {
        Wagon *w = &WG[k];
        if (!w->active || w->p < 0) continue;
        float x = w->ax + (w->bx - w->ax) * w->p, y = w->ay + (w->by - w->ay) * w->p;
        DrawRectangleV((Vector2){ CX(x) - 2 * ks, CY(y) - 2 * ks }, (Vector2){ 4 * ks, 4 * ks }, (Color){ 224, 192, 128, 255 });
    }

    /* transmission lines; interconnectors in green */
    for (int e = 0; e < ne; e++) {
        float ax, ay, bx, by;
        node_xy(E[e].a, &ax, &ay);
        node_xy(E[e].b, &bx, &by);
        Color lc = E[e].down ? (Color){ 230, 60, 60, 255 } : E[e].inter ? (Color){ 120, 255, 200, 255 } : (Color){ 150, 220, 255, 255 };
        DrawLineEx((Vector2){ CX(ax), CY(ay) }, (Vector2){ CX(ax + (bx - ax) * E[e].p), CY(ay + (by - ay) * E[e].p) },
                   1.6f * ks, lc);
    }

    /* works to their ore and coal pockets */
    for (int i = 0; i < nt; i++)
        if (T[i].pocket >= 0) {
            Pocket *pk = &PK[T[i].pocket];
            DrawLineEx((Vector2){ CX(pk->x), CY(pk->y) }, (Vector2){ CX(T[i].x), CY(T[i].y) }, 1,
                       (Color){ 255, 200, 120, 110 });
        }

    /* towns and works */
    for (int i = 0; i < nt; i++) {
        Town *tw = &T[i];
        float x = CX(tw->x), y = CY(tw->y);
        float r = fminf(10, 2 + sqrtf(tw->pop) * 0.45f) * ks;
        if (phase == 2) {
            int root = root_of(i);
            Color ring;
            if (csup[root] <= 0) ring = (Color){ 110, 110, 110, 255 };
            else if (csup[root] - cdem[root] <= 0) ring = (Color){ 255, 140, 0, 255 };
            else ring = WHITE;
            DrawCircleLinesV((Vector2){ x, y }, r + 2.5f * ks, ring);
        }
        if (tw->city) {
            DrawCircleLinesV((Vector2){ x, y }, r + 4 * ks, (Color){ 255, 215, 0, 255 });
            DrawCircleLinesV((Vector2){ x, y }, r + 5 * ks, (Color){ 255, 215, 0, 255 });
        }
        Color c;
        if (tw->kind == K_FACTORY) c = (Color){ 255, 77, 109, 255 };
        else if (tw->kind == K_WAREHOUSE) c = (Color){ 199, 125, 255, 255 };
        else if (tw->kind == K_RIVER) c = (Color){ 155, 231, 255, 255 };
        else if (tw->kind == K_LUMBER) c = (Color){ 63, 191, 95, 255 };
        else if (tw->kind == K_MINE) c = (Color){ 196, 148, 96, 255 };
        else if (tw->kind == K_FARM) c = (Color){ 150, 230, 90, 255 };
        else if (tw->kind == K_MILL) c = (Color){ 100, 210, 180, 255 };
        else if (tw->kind == K_PORT && tw->shipyard) c = (Color){ 255, 107, 107, 255 };
        else if (tw->kind == K_PORT) c = (Color){ 255, 159, 67, 255 };
        else c = (Color){ 255, 224, 138, 255 };
        if (tw->kind == K_FACTORY) DrawRectangleV((Vector2){ x - r, y - r }, (Vector2){ 2 * r, 2 * r }, c);
        else if (tw->kind == K_MINE) DrawPoly((Vector2){ x, y }, 3, r * 1.3f, 90, c);
        else if (tw->kind == K_MILL) DrawPoly((Vector2){ x, y }, 4, r * 1.1f, 45, c);
        else DrawCircleV((Vector2){ x, y }, r, c);
    }
    /* names */
    int lf = H / 56;
    for (int i = 0; i < nt; i++) {
        Town *tw = &T[i];
        float x = CX(tw->x), y = CY(tw->y);
        float r = fminf(10, 2 + sqrtf(tw->pop) * 0.45f) * ks;
        int w = MeasureText(tw->name, lf);
        int lx = (int)(x - w * 0.5f), ly = (int)(y + r + 2);
        DrawText(tw->name, lx + 1, ly + 1, lf, (Color){ 0, 0, 0, 200 });
        DrawText(tw->name, lx, ly, lf, (Color){ 240, 246, 250, 235 });
    }

    /* power plants, batteries and dams */
    for (int j = 0; j < np; j++) {
        Plant *pl = &PL[j];
        float x = CX(pl->x), y = CY(pl->y);
        int down = pl->built && gt < pl->down_until;
        if (pl->battery) {
            Color c = pl->built ? (Color){ 120, 255, 160, 255 } : (Color){ 120, 255, 160, 90 };
            DrawRectangleV((Vector2){ x - 4 * ks, y - 4 * ks }, (Vector2){ 8 * ks, 8 * ks }, c);
            DrawRectangleLinesEx((Rectangle){ x - 4 * ks, y - 4 * ks, 8 * ks, 8 * ks }, 1, BLACK);
        } else if (pl->coal) {
            Color c = (pl->built && !down) ? (Color){ 255, 210, 63, 255 } : (Color){ 255, 210, 63, 90 };
            DrawRectangleV((Vector2){ x - 5 * ks, y - 5 * ks }, (Vector2){ 10 * ks, 10 * ks }, c);
            DrawRectangleLinesEx((Rectangle){ x - 5 * ks, y - 5 * ks, 10 * ks, 10 * ks }, 1, BLACK);
        } else {
            Color c = (pl->built && !down) ? (Color){ 56, 225, 255, 255 } : (Color){ 56, 225, 255, 90 };
            DrawPoly((Vector2){ x, y }, 4, 6 * ks, 45, c);
            DrawRectangleV((Vector2){ x - 6 * ks, y - 1 * ks }, (Vector2){ 12 * ks, 2 * ks }, WHITE);
        }
        if (!pl->built)
            DrawRing((Vector2){ x, y }, 9 * ks, 11 * ks, -90, -90 + 360 * pl->prog, 24, WHITE);
    }
#undef CX
#undef CY

    draw_panel(W - PW, PW, H);
}

static void grid_hud(float t) {
    (void)t;
    int fs = GetScreenHeight() / 40;
    DrawText(TextFormat("grid: phase %d, stage %s, towns %d, plants %d, seed %u", phase, STAGES[stage], nt, np, run_seed),
             fs / 2, fs / 2 + 2 * fs + 6, fs, (Color){ 120, 220, 255, 255 });
}

const Scene scene_grid = { "grid", SCENE_SECS, grid_init, grid_update, draw_grid, grid_hud };
