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

enum { K_VILLAGE, K_PORT, K_LUMBER, K_RIVER, K_WAREHOUSE, K_FACTORY };
enum { SITE_COAST, SITE_FOREST, SITE_RIVERSIDE };

typedef struct { int x, y, i, kind, shipyard, linked, coastal, pocket; float pop, cap, demand; char name[24]; } Town;
typedef struct { int x, y, i, pocket, coal, built; float mw, prog, buildT, down_until; char name[24]; } Plant;
typedef struct { int a, b; float p; int down; float repair; } Edge;   /* node ids; down = cut by a storm */
typedef struct { int active, port, wh, n; float p; int px[MAXPATH], py[MAXPATH]; } Ship;
typedef struct { int active, from, to_town; float ax, ay, bx, by, p, delay; } Wagon;
typedef struct { int from, to; float p; } Timber;
typedef struct { int x, y, coal, disc; } Pocket;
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
    uint32_t sa = rnd_u32(), sb = rnd_u32(), sf = rnd_u32();
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            float m = -1;
            for (int l = 0; l < nl; l++) {
                float d = hypotf(x - lx[l], y - ly[l]) / lr[l];
                m = fmaxf(m, 1 - d * d);
            }
            /* a sea border: land sinks within a fifth of the grid of each edge, so the island never reaches the frame */
            float ex = fminf((float)x, (float)(GW - 1 - x)) / (GW * 0.2f);
            float ey = fminf((float)y, (float)(GH - 1 - y)) / (GH * 0.2f);
            float edge = fminf(1.0f, fminf(ex, ey));
            edge = edge * edge * (3 - 2 * edge);
            Ele[y * GW + x] = 0.85f * m + 0.42f * fbm(x / 12.0f, y / 12.0f, 5, sa) + 0.10f * fbm(x / 4.0f, y / 4.0f, 2, sb)
                              - 0.7f * (1 - edge);
        }
    /* sea level chosen so about 40% of cells are land */
    static float tmp[NCELL];
    memcpy(tmp, Ele, sizeof tmp);
    qsort(tmp, NCELL, sizeof(float), cmp_float);
    Sea = tmp[(int)(NCELL * 0.6f)];
    for (int i = 0; i < NCELL; i++) Land[i] = Ele[i] >= Sea;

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
                                                  kind == K_WAREHOUSE ? 450 : 600);
    t->coastal = DSea[t->i] == 1;
    snprintf(t->name, sizeof t->name, "%s%s", NAMES[rnd_u32() % 24], ENDS[rnd_u32() % 10]);
    t->pocket = -1;
    return k;
}

static int site_ok(int i, int mode) {
    switch (mode) {
    case SITE_COAST: return DSea[i] == 1;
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
            if (Land[j] || prv[j] != -2) continue;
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
    for (int i = 0; i < nt; i++)
        T[i].demand = (T[i].pop * 0.02f + (T[i].kind == K_FACTORY ? T[i].pop * 0.03f : 0)) * df;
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
    E[ne].a = bb; E[ne].b = ba; E[ne].p = 0; E[ne].down = 0; ne++;   /* from the powered node out to the town */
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
    if (bn >= 0 && ne < MAXE) { E[ne].a = NODE_PLANT(j); E[ne].b = bn; E[ne].p = 0; E[ne].down = 0; ne++; }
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

/* disasters, and the crews that repair the lines (phase 3) */
static void step_disasters(float dt) {
    for (int e = 0; e < ne; e++)
        if (E[e].down && gt >= E[e].repair) { E[e].down = 0; nrepairs++; logmsg("Crews restore a cut transmission line"); }
    dis_next -= dt;
    if (dis_next > 0) return;
    dis_next = 14 + frnd() * 8;
    ndis++;
    reserve = fminf(1.4f, reserve + 0.08f);            /* the utility learns: hold more reserve */
    int kind = (int)(rnd_u32() % 5);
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
    } else {
        for (int tries = 0; tries < 30; tries++) {
            int j = (int)(rnd_u32() % (np ? np : 1));
            if (np && PL[j].coal && PL[j].built && gt >= PL[j].down_until) {
                PL[j].down_until = gt + 15;
                logmsg("Fire at %s: offline 15 s", PL[j].name);
                return;
            }
        }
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
        pl->prog += dt / pl->buildT;
        if (pl->prog >= 1) {
            pl->built = 1;
            logmsg("%s online: +%.0f MW", pl->name, pl->mw);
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
}

/* ---- animation ---- */
static void step_anim(float dt) {
    for (int k = 0; k < MAXS; k++) {
        Ship *s = &SH[k];
        if (!s->active) continue;
        s->p += dt / 10;
        if (s->p >= 1) { s->active = 0; add_wagons(s->wh); }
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
    if (phase == 3) want = fmaxf(want, 8);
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

/* one row of the panel: a colour swatch (circle, or square for works), a label, and a count */
static int panel_row(int x, int w, int y, int fs, Color sw, int square, const char *label, int count) {
    int half = fs / 3;
    int cx = x + half, cy = y + fs / 2;
    if (square) DrawRectangle(cx - half, cy - half, 2 * half, 2 * half, sw);
    else DrawCircle(cx, cy, (float)half, sw);
    int f = fs * 4 / 5;
    DrawText(label, x + 2 * half + 8, y + (fs - f) / 2, f, (Color){ 220, 228, 236, 255 });
    const char *c = TextFormat("%d", count);
    DrawText(c, x + w - MeasureText(c, f), y + (fs - f) / 2, f, WHITE);
    return y + fs * 6 / 5;
}

/* the right-hand panel: phase and stage, population, towns by kind with the colour each is drawn in,
   and the grid figures in phase 2 */
static void draw_panel(int x0, int pw, int H) {
    int fs = H / 40, pad = fs * 3 / 4;
    int x = x0 + pad, w = pw - 2 * pad;
    Color grey = { 159, 176, 192, 255 }, rule = { 40, 70, 100, 255 };
    DrawRectangle(x0, 0, pw, H, (Color){ 6, 10, 16, 236 });
    DrawRectangle(x0, 0, 2, H, rule);

    int y = pad;
    float p0 = phase == 1 ? 0 : (phase == 2 ? P1_LEN : P1_LEN + P2_LEN);
    float plen = phase == 1 ? P1_LEN : (phase == 2 ? P2_LEN : P3_LEN);
    DrawText(phase == 1 ? "Pre-population" : phase == 2 ? "Power grid" : (done ? "Test complete" : "Resilience test"),
             x, y, fs, WHITE);
    y += fs + 2;
    DrawText(phase == 1 ? TextFormat("year %d", year) : TextFormat("+%.0f s", gt - p0), x, y, fs * 3 / 4, grey);
    y += fs * 3 / 4 + 6;
    float frac = fminf(1.0f, (gt - p0) / plen);
    DrawRectangle(x, y, w, 6, (Color){ 28, 38, 50, 255 });
    DrawRectangle(x, y, (int)(w * frac), 6, (Color){ 74, 163, 255, 255 });
    y += 6 + pad;
    DrawText(TextFormat("Stage %d of %d", stage + 1, NSTAGES), x, y, fs * 3 / 4, (Color){ 255, 214, 120, 255 });
    y += fs * 3 / 4 + 2;
    DrawText(STAGES[stage], x, y, fs * 4 / 5, WHITE);
    y += fs + pad;
    DrawRectangle(x, y, w, 1, rule);
    y += pad;

    float pop = 0;
    for (int i = 0; i < nt; i++) pop += T[i].pop;
    DrawText("Population", x, y, fs * 3 / 4, grey);
    y += fs * 3 / 4 + 2;
    DrawText(TextFormat("%d", (int)pop), x, y, fs * 3 / 2, WHITE);
    y += fs * 3 / 2 + pad;
    DrawRectangle(x, y, w, 1, rule);
    y += pad;

    DrawText("Towns", x, y, fs * 3 / 4, grey);
    y += fs * 3 / 4 + 4;
    int nvill = 0, nport = 0, nyard = 0, nlum = 0, nriv = 0, nwh = 0, nfac = 0;
    for (int i = 0; i < nt; i++) {
        switch (T[i].kind) {
        case K_VILLAGE: nvill++; break;
        case K_PORT: if (T[i].shipyard) nyard++; else nport++; break;
        case K_LUMBER: nlum++; break;
        case K_RIVER: nriv++; break;
        case K_WAREHOUSE: nwh++; break;
        case K_FACTORY: nfac++; break;
        }
    }
    y = panel_row(x, w, y, fs, (Color){ 255, 224, 138, 255 }, 0, "Fishing villages", nvill);
    y = panel_row(x, w, y, fs, (Color){ 255, 159, 67, 255 }, 0, "Trading ports", nport);
    y = panel_row(x, w, y, fs, (Color){ 255, 107, 107, 255 }, 0, "Shipyards", nyard);
    y = panel_row(x, w, y, fs, (Color){ 63, 191, 95, 255 }, 0, "Forest camps", nlum);
    y = panel_row(x, w, y, fs, (Color){ 155, 231, 255, 255 }, 0, "River towns", nriv);
    y = panel_row(x, w, y, fs, (Color){ 199, 125, 255, 255 }, 0, "River-mouth warehouses", nwh);
    y = panel_row(x, w, y, fs, (Color){ 255, 77, 109, 255 }, 1, "Rapids works", nfac);
    y += pad;

    if (phase >= 2) {
        DrawRectangle(x, y, w, 1, rule);
        y += pad;
        int ncoal = 0, nhyd = 0, nbuilt = 0, nback = 0;
        float sup = 0, dem = 0;
        int powered = 0;
        for (int j = 0; j < np; j++) {
            if (PL[j].built) { nbuilt++; sup += plant_mw(j); }
            if (!PL[j].built) nback++;
            if (PL[j].coal) ncoal++; else nhyd++;
        }
        for (int i = 0; i < nt; i++) { dem += T[i].demand; if (csup[root_of(i)] > 0) powered++; }
        DrawText("Utility", x, y, fs * 3 / 4, grey);
        y += fs * 3 / 4 + 4;
        y = panel_row(x, w, y, fs, (Color){ 255, 210, 63, 255 }, 1, "Coal plants", ncoal);
        y = panel_row(x, w, y, fs, (Color){ 56, 225, 255, 255 }, 0, "Hydro dams", nhyd);
        y = panel_row(x, w, y, fs, WHITE, 0, "Online", nbuilt);
        y = panel_row(x, w, y, fs, (Color){ 120, 120, 120, 255 }, 0, "Under construction", nback);
        DrawText(TextFormat("supply %.0f MW  demand %.0f MW", sup, dem), x, y, fs * 4 / 5, (Color){ 255, 210, 63, 255 });
        y += fs * 6 / 5;
        y = panel_row(x, w, y, fs, WHITE, 0, "Towns powered", powered);
        DrawText(TextFormat("cash %.0f   reserve %.2fx", cash, reserve), x, y, fs * 4 / 5, grey);
        y += fs * 6 / 5;
        if (phase == 3 || done) {
            DrawRectangle(x, y, w, 1, rule);
            y += pad;
            DrawText("Disasters", x, y, fs * 3 / 4, grey);
            y += fs * 3 / 4 + 4;
            y = panel_row(x, w, y, fs, (Color){ 255, 80, 80, 255 }, 0, "Disasters so far", ndis);
            y = panel_row(x, w, y, fs, (Color){ 120, 220, 140, 255 }, 0, "Lines repaired", nrepairs);
            int cut = 0;
            for (int e = 0; e < ne; e++) if (E[e].down) cut++;
            y = panel_row(x, w, y, fs, (Color){ 255, 80, 80, 255 }, 0, "Lines down now", cut);
            DrawText(TextFormat("unserved %.0f MW-s", unserved_mws), x, y, fs * 4 / 5, (Color){ 255, 120, 120, 255 });
            y += fs * 6 / 5;
            if (gt < drought_until) { DrawText("drought: hydro -40%", x, y, fs * 4 / 5, (Color){ 255, 170, 80, 255 }); y += fs * 6 / 5; }
            if (gt < heat_until) { DrawText("heatwave: demand +30%", x, y, fs * 4 / 5, (Color){ 255, 170, 80, 255 }); y += fs * 6 / 5; }
        }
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

    /* transmission lines */
    for (int e = 0; e < ne; e++) {
        float ax, ay, bx, by;
        node_xy(E[e].a, &ax, &ay);
        node_xy(E[e].b, &bx, &by);
        Color lc = E[e].down ? (Color){ 230, 60, 60, 255 } : (Color){ 255, 210, 63, 255 };
        DrawLineEx((Vector2){ CX(ax), CY(ay) }, (Vector2){ CX(ax + (bx - ax) * E[e].p), CY(ay + (by - ay) * E[e].p) },
                   1.6f * ks, lc);
    }

    /* factory to pocket links */
    for (int i = 0; i < nt; i++)
        if (T[i].pocket >= 0) {
            Pocket *pk = &PK[T[i].pocket];
            DrawLineEx((Vector2){ CX(pk->x), CY(pk->y) }, (Vector2){ CX(T[i].x), CY(T[i].y) }, 1,
                       (Color){ 255, 200, 120, 110 });
        }

    /* towns */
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
        Color c;
        if (tw->kind == K_FACTORY) c = (Color){ 255, 77, 109, 255 };
        else if (tw->kind == K_WAREHOUSE) c = (Color){ 199, 125, 255, 255 };
        else if (tw->kind == K_RIVER) c = (Color){ 155, 231, 255, 255 };
        else if (tw->kind == K_LUMBER) c = (Color){ 63, 191, 95, 255 };
        else if (tw->kind == K_PORT && tw->shipyard) c = (Color){ 255, 107, 107, 255 };
        else if (tw->kind == K_PORT) c = (Color){ 255, 159, 67, 255 };
        else c = (Color){ 255, 224, 138, 255 };
        if (tw->kind == K_FACTORY) DrawRectangleV((Vector2){ x - r, y - r }, (Vector2){ 2 * r, 2 * r }, c);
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

    /* power plants and dams */
    for (int j = 0; j < np; j++) {
        Plant *pl = &PL[j];
        float x = CX(pl->x), y = CY(pl->y);
        int down = pl->built && gt < pl->down_until;
        if (pl->coal) {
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
