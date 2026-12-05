/*
 * tron_web.c - Tron-style spiders weaving a hanging web, drawn as vector lines.
 *
 * The plane (y = 0) is a glowing grid that spiders walk on. Threads hang below it.
 * Each thread is pinned to the plane where its spider arrived, then grows a node every
 * few seconds. Spiders sometimes branch a new thread off an existing node, or merge two
 * threads together, like commits and branches in git.
 *
 * Fabric: nodes are verlet points, edges are springs, plane anchors are pinned.
 *
 * Build: see Makefile. Keys: ESC quits.
 * Flags: --seed N  --spiders N  --hud  --fullscreen  --seconds N  --shot FILE
 */

#include "raylib.h"
#include "raymath.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_NODES    8192
#define MAX_EDGES     16384
#define MAX_THREADS   2048
#define MAX_SPIDERS   20
#define MIN_SPIDERS   8
#define PLANE_HALF    40.0f
#define GRID_STEP     4.0f
#define WEB_DEPTH     34.0f
#define GRAVITY       (-4.0f)
#define DAMPING       0.985f
#define SPRING_ITERS  6
#define SUBSTEPS      3
#define SPIDER_SPEED  4.0f
#define PREGEN_SECS   40.0f
#define SIM_DT        (1.0f / 30.0f)
#define NODE_CAP      (MAX_NODES - 128)
#define EDGE_CAP      (MAX_EDGES - 128)
#define THREAD_CAP    (MAX_THREADS - 32)
#define PI_F          3.14159265f

typedef struct { Vector3 p, pp; int pinned; float born; } Node;
typedef struct { int a, b; float rest; } Edge;
typedef struct { int tail; int len; int target_len; } Thread;

enum { S_WALK, S_WORK };

typedef struct {
    Vector3 pos, target;
    float heading;
    int state;
    int thread;            /* thread being worked, or -1 */
    int pending;           /* node to branch from once we arrive, or -1 */
    float timer;           /* seconds until the next commit (node) */
    Vector3 foot[4], foot_from[4], foot_goal[4];
    float step[4];         /* 0..1 while a leg is lifting; 1 = planted */
    int next_group;        /* which diagonal pair steps next */
} Spider;

static Node   g_nodes[MAX_NODES];
static Edge   g_edges[MAX_EDGES];
static Thread g_threads[MAX_THREADS];
static Spider g_spiders[MAX_SPIDERS];
static int    g_nnodes, g_nedges, g_nthreads, g_nspiders;
static float  g_time;

/* ---------- helpers ---------- */

static float randf(float a, float b) { return a + (b - a) * ((float)rand() / (float)RAND_MAX); }
static int   randi(int n) { return rand() % n; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static Vector3 V3(float x, float y, float z) { Vector3 v = { x, y, z }; return v; }
static int   leg_group(int k) { return (k == 0 || k == 3) ? 0 : 1; }  /* diagonal gait pairs */

static Vector3 random_plane_point(void) {
    return V3(randf(-PLANE_HALF + 3, PLANE_HALF - 3), 0, randf(-PLANE_HALF + 3, PLANE_HALF - 3));
}

/* ---------- web graph ---------- */

static int add_node(Vector3 p, int pinned) {
    Node *n = &g_nodes[g_nnodes];
    n->p = p;
    n->pp = p;
    n->pinned = pinned;
    n->born = g_time;
    return g_nnodes++;
}

static void add_edge(int a, int b) {
    Edge *e = &g_edges[g_nedges++];
    e->a = a;
    e->b = b;
    e->rest = Vector3Distance(g_nodes[a].p, g_nodes[b].p);
}

static int new_thread(int tail) {
    Thread *t = &g_threads[g_nthreads];
    t->tail = tail;
    t->len = 1;
    t->target_len = 4 + randi(7);
    return g_nthreads++;
}

/* ---------- spiders ---------- */

static Vector3 leg_ideal(const Spider *s, int k) {
    float h = s->heading;
    Vector3 f = V3(sinf(h), 0, cosf(h));
    Vector3 sd = V3(cosf(h), 0, -sinf(h));
    float side = (k & 1) ? 1.0f : -1.0f;      /* 0 front-left, 1 front-right, 2 back-left, 3 back-right */
    float along = (k < 2) ? 1.0f : -1.0f;
    return V3(s->pos.x + sd.x * side * 2.4f + f.x * along * 1.8f, 0,
              s->pos.z + sd.z * side * 2.4f + f.z * along * 1.8f);
}

static void spider_choose_anchor(Spider *s) {
    s->target = random_plane_point();
    s->pending = -1;
    s->state = S_WALK;
}

static void spider_arrive(Spider *s) {
    if (s->pending >= 0) {
        /* branch: hang a new thread from an existing node and start working on it */
        int from = s->pending;
        s->pending = -1;
        Vector3 bp = g_nodes[from].p;
        float y = clampf(bp.y - randf(1.3f, 1.9f), -WEB_DEPTH, 0);
        int n = add_node(V3(bp.x + randf(-1, 1), y, bp.z + randf(-1, 1)), 0);
        add_edge(from, n);
        s->thread = new_thread(n);
    } else {
        /* new thread: the spider leaves its last node on the plane, pinned */
        int a = add_node(V3(s->pos.x, 0, s->pos.z), 1);
        s->thread = new_thread(a);
    }
    s->timer = randf(1.0f, 2.5f);
    s->state = S_WORK;
}

static void spider_finish(Spider *s) {
    int my_tail = g_threads[s->thread].tail;
    s->thread = -1;
    float r = randf(0, 1);

    if (r < 0.55f) {                       /* new thread somewhere else on the plane */
        spider_choose_anchor(s);
        return;
    }
    if (r < 0.85f) {                       /* branch off a node deeper in the web */
        for (int tries = 0; tries < 8; tries++) {
            int k = randi(g_nnodes);
            float y = g_nodes[k].p.y;
            if (y < -1.5f && y > -WEB_DEPTH + 4.0f) {
                s->pending = k;
                s->target = V3(g_nodes[k].p.x, 0, g_nodes[k].p.z);
                s->state = S_WALK;
                return;
            }
        }
        spider_choose_anchor(s);
        return;
    }
    /* merge: link this thread's tail to the nearest other thread's tail, if one is close */
    int best = -1;
    float bd = 18.0f;
    for (int i = 0; i < g_nthreads; i++) {
        int t = g_threads[i].tail;
        if (t == my_tail) continue;
        float d = Vector3Distance(g_nodes[my_tail].p, g_nodes[t].p);
        if (d < bd) { bd = d; best = t; }
    }
    if (best >= 0) add_edge(my_tail, best);
    spider_choose_anchor(s);
}

static void spider_commit(Spider *s) {
    Thread *t = &g_threads[s->thread];
    Vector3 tp = g_nodes[t->tail].p;
    Vector3 np = V3(tp.x + randf(-0.9f, 0.9f), clampf(tp.y - randf(1.2f, 1.8f), -WEB_DEPTH, 0),
                    tp.z + randf(-0.9f, 0.9f));
    int n = add_node(np, 0);
    add_edge(t->tail, n);
    t->tail = n;
    t->len++;
    s->timer = randf(2.0f, 3.5f);
    if (t->len >= t->target_len || np.y <= -WEB_DEPTH + 0.01f) spider_finish(s);
}

static void update_legs(Spider *s, float dt) {
    int stepping = 0;
    int need[4] = { 0, 0, 0, 0 };
    int need_group[2] = { 0, 0 };

    /* advance legs already lifting; note which planted legs have fallen behind */
    for (int k = 0; k < 4; k++) {
        if (s->step[k] < 1.0f) {
            stepping = 1;
            s->step[k] = fminf(1.0f, s->step[k] + dt * 5.0f);
            float u = s->step[k];
            Vector3 p = Vector3Lerp(s->foot_from[k], s->foot_goal[k], u);
            p.y = sinf(u * PI_F) * 1.0f;      /* arc over the plane */
            s->foot[k] = p;
        } else {
            Vector3 ideal = leg_ideal(s, k);
            float dx = ideal.x - s->foot[k].x, dz = ideal.z - s->foot[k].z;
            if (sqrtf(dx * dx + dz * dz) > 1.2f) {
                need[k] = 1;
                need_group[leg_group(k)] = 1;
            }
        }
    }

    /* diagonal gait: one pair of legs lifts at a time, and the pairs take turns */
    if (stepping) return;
    int g = s->next_group;
    if (!need_group[g]) g = 1 - g;
    if (!need_group[g]) return;

    for (int k = 0; k < 4; k++) {
        if (!need[k] || leg_group(k) != g) continue;
        s->foot_from[k] = s->foot[k];
        s->foot_from[k].y = 0;
        s->foot_goal[k] = leg_ideal(s, k);
        s->step[k] = 0;
    }
    s->next_group = 1 - g;
}

static void spider_update(Spider *s, float dt) {
    if (s->state == S_WALK) {
        Vector3 d = V3(s->target.x - s->pos.x, 0, s->target.z - s->pos.z);
        float dist = sqrtf(d.x * d.x + d.z * d.z);
        float step = SPIDER_SPEED * dt;
        if (dist > step) {
            d.x /= dist;
            d.z /= dist;
            s->pos.x += d.x * step;
            s->pos.z += d.z * step;
            float diff = atan2f(d.x, d.z) - s->heading;
            while (diff > PI_F) diff -= 2 * PI_F;
            while (diff < -PI_F) diff += 2 * PI_F;
            s->heading += diff * clampf(dt * 6.0f, 0, 1);
        } else {
            s->pos.x = s->target.x;
            s->pos.z = s->target.z;
            spider_arrive(s);
        }
    } else {
        s->timer -= dt;
        if (s->timer <= 0.0f) spider_commit(s);
    }
    update_legs(s, dt);
}

static void spider_init(Spider *s) {
    memset(s, 0, sizeof(*s));
    s->pos = random_plane_point();
    s->heading = randf(-PI_F, PI_F);
    s->thread = -1;
    s->pending = -1;
    for (int k = 0; k < 4; k++) {
        s->foot[k] = leg_ideal(s, k);
        s->foot_goal[k] = s->foot[k];
        s->foot_from[k] = s->foot[k];
        s->step[k] = 1.0f;
    }
    spider_choose_anchor(s);
}

/* ---------- fabric physics ---------- */

static void physics_step(float dt) {
    for (int i = 0; i < g_nnodes; i++) {
        Node *n = &g_nodes[i];
        if (n->pinned) continue;
        Vector3 old = n->p;
        Vector3 v = Vector3Scale(Vector3Subtract(n->p, n->pp), DAMPING);
        n->p = V3(old.x + v.x, old.y + v.y + GRAVITY * dt * dt, old.z + v.z);
        n->pp = old;
    }
    for (int it = 0; it < SPRING_ITERS; it++) {
        for (int e = 0; e < g_nedges; e++) {
            Node *a = &g_nodes[g_edges[e].a];
            Node *b = &g_nodes[g_edges[e].b];
            if (a->pinned && b->pinned) continue;
            Vector3 d = Vector3Subtract(b->p, a->p);
            float len = Vector3Length(d);
            if (len < 1e-5f) continue;
            float diff = (len - g_edges[e].rest) / len;
            if (a->pinned)      b->p = Vector3Subtract(b->p, Vector3Scale(d, diff));
            else if (b->pinned) a->p = Vector3Add(a->p, Vector3Scale(d, diff));
            else {
                Vector3 corr = Vector3Scale(d, diff * 0.5f);
                a->p = Vector3Add(a->p, corr);
                b->p = Vector3Subtract(b->p, corr);
            }
        }
    }
    for (int i = 0; i < g_nnodes; i++)
        if (g_nodes[i].p.y < -WEB_DEPTH) g_nodes[i].p.y = -WEB_DEPTH;
}

static void sim_step(float dt) {
    for (int i = 0; i < g_nspiders; i++) spider_update(&g_spiders[i], dt);
    for (int i = 0; i < 3; i++) physics_step(dt / 3.0f);
    g_time += dt;
}

static void init_web(int nspiders) {
    g_nnodes = g_nedges = g_nthreads = 0;
    g_time = 0;
    g_nspiders = nspiders;
    for (int i = 0; i < nspiders; i++) spider_init(&g_spiders[i]);
    /* pre-generate some web so the first frame is not empty */
    for (float t = 0; t < PREGEN_SECS; t += SIM_DT) sim_step(SIM_DT);
}

static int web_full(void) {
    return g_nnodes >= NODE_CAP || g_nedges >= EDGE_CAP || g_nthreads >= THREAD_CAP;
}

/* ---------- vector drawing ---------- */

static void draw_cross(Vector3 c, float s, Color col) {
    DrawLine3D(V3(c.x - s, c.y, c.z), V3(c.x + s, c.y, c.z), col);
    DrawLine3D(V3(c.x, c.y - s, c.z), V3(c.x, c.y + s, c.z), col);
    DrawLine3D(V3(c.x, c.y, c.z - s), V3(c.x, c.y, c.z + s), col);
}

/* wireframe octahedron, rotated around Y by heading h */
static void draw_oct(Vector3 c, float h, float sx, float sy, float sz, Color col) {
    float cs = cosf(h), sn = sinf(h);
    Vector3 loc[6] = { { sx, 0, 0 }, { -sx, 0, 0 }, { 0, sy, 0 }, { 0, -sy, 0 }, { 0, 0, sz }, { 0, 0, -sz } };
    Vector3 w[6];
    for (int i = 0; i < 6; i++)
        w[i] = V3(c.x + loc[i].x * cs + loc[i].z * sn, c.y + loc[i].y, c.z - loc[i].x * sn + loc[i].z * cs);
    static const int eq[4] = { 0, 4, 1, 5 };
    for (int i = 0; i < 4; i++) {
        DrawLine3D(w[eq[i]], w[eq[(i + 1) % 4]], col);
        DrawLine3D(w[2], w[eq[i]], col);
        DrawLine3D(w[3], w[eq[i]], col);
    }
}

static Color web_color(float y, int alpha) {
    float t = clampf(-y / WEB_DEPTH, 0, 1);
    Color c = { (unsigned char)(20 + 170 * t), (unsigned char)(240 - 150 * t), 255, (unsigned char)alpha };
    return c;
}

static void draw_plane(void) {
    Color grid = { 0, 140, 170, 70 };
    for (float x = -PLANE_HALF; x <= PLANE_HALF + 0.01f; x += GRID_STEP) {
        DrawLine3D(V3(x, 0, -PLANE_HALF), V3(x, 0, PLANE_HALF), grid);
        DrawLine3D(V3(-PLANE_HALF, 0, x), V3(PLANE_HALF, 0, x), grid);
    }
}

static void draw_web(void) {
    for (int e = 0; e < g_nedges; e++) {
        Node *a = &g_nodes[g_edges[e].a], *b = &g_nodes[g_edges[e].b];
        float mid_y = 0.5f * (a->p.y + b->p.y);
        DrawLine3D(a->p, b->p, web_color(mid_y, 170));
    }
    for (int i = 0; i < g_nnodes; i++) {
        Node *n = &g_nodes[i];
        float flash = clampf(1.0f - (g_time - n->born) / 2.0f, 0, 1);
        if (n->pinned) {
            Color m = { 255, 80, 200, (unsigned char)(200 + 55 * flash) };
            draw_cross(n->p, 0.7f, m);
        } else {
            draw_cross(n->p, 0.2f + 0.2f * flash, web_color(n->p.y, (int)(160 + 95 * flash)));
        }
    }
}

static void draw_spiders(void) {
    Color body = { 255, 150, 40, 255 };
    Color legc = { 255, 210, 110, 255 };
    for (int i = 0; i < g_nspiders; i++) {
        Spider *s = &g_spiders[i];
        float h = s->heading;
        Vector3 f = V3(sinf(h), 0, cosf(h));
        Vector3 sd = V3(cosf(h), 0, -sinf(h));
        Vector3 c = V3(s->pos.x, 1.2f, s->pos.z);
        draw_oct(V3(c.x - f.x * 1.5f, c.y, c.z - f.z * 1.5f), h, 1.0f, 0.9f, 1.3f, body);  /* abdomen */
        draw_oct(V3(c.x + f.x * 1.0f, c.y, c.z + f.z * 1.0f), h, 0.6f, 0.5f, 0.6f, body);  /* head */
        for (int k = 0; k < 4; k++) {
            float side = (k & 1) ? 1.0f : -1.0f;
            float along = (k < 2) ? 1.0f : -1.0f;
            Vector3 hip = V3(s->pos.x + sd.x * side * 0.8f + f.x * along * 0.9f, 1.1f,
                             s->pos.z + sd.z * side * 0.8f + f.z * along * 0.9f);
            Vector3 foot = s->foot[k];
            Vector3 knee = V3((hip.x + foot.x) * 0.5f + sd.x * side * 1.2f, (hip.y + foot.y) * 0.5f + 1.0f,
                              (hip.z + foot.z) * 0.5f + sd.z * side * 1.2f);
            DrawLine3D(hip, knee, legc);
            DrawLine3D(knee, foot, legc);
            draw_cross(V3(foot.x, 0.02f, foot.z), 0.25f, legc);
        }
    }
}

/* ---------- main ---------- */

int main(int argc, char **argv) {
    unsigned int seed = (unsigned int)time(NULL);
    int spiders = 0, show_hud = 0, fullscreen = 0;
    float max_seconds = 0;
    const char *shot = NULL;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = (unsigned int)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--spiders") && i + 1 < argc) spiders = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) max_seconds = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--hud")) show_hud = 1;
        else if (!strcmp(argv[i], "--fullscreen")) fullscreen = 1;
    }
    srand(seed);
    if (spiders <= 0) spiders = MIN_SPIDERS + randi(MAX_SPIDERS - MIN_SPIDERS + 1);
    if (spiders > MAX_SPIDERS) spiders = MAX_SPIDERS;

    InitWindow(1280, 720, "Tron Spiders");
    if (fullscreen) ToggleFullscreen();
    SetTargetFPS(60);

    init_web(spiders);

    Camera3D cam = { 0 };
    cam.fovy = 50.0f;
    cam.projection = CAMERA_PERSPECTIVE;
    cam.up = V3(0, 1, 0);

    while (!WindowShouldClose()) {
        float dt = fminf(GetFrameTime(), 0.05f);
        if (web_full()) init_web(spiders);   /* start a fresh web once the cap is reached */
        sim_step(dt);

        /* slow orbit with a gentle bob, always above the plane looking into the web */
        float rt = (float)GetTime();
        float ang = rt * 0.035f + 0.3f * sinf(rt * 0.011f);
        float radius = 62.0f;
        cam.position = V3(radius * cosf(ang), 24.0f + 6.0f * sinf(rt * 0.07f), radius * sinf(ang));
        cam.target = V3(0, -6, 0);

        BeginDrawing();
        ClearBackground((Color){ 4, 8, 14, 255 });
        BeginMode3D(cam);
        BeginBlendMode(BLEND_ADDITIVE);
        draw_plane();
        draw_web();
        draw_spiders();
        EndBlendMode();
        EndMode3D();
        if (show_hud) {
            DrawText(TextFormat("nodes %d | threads %d | spiders %d", g_nnodes, g_nthreads, g_nspiders),
                     10, 10, 18, (Color){ 120, 220, 255, 255 });
            DrawFPS(10, 34);
        }
        if (shot && rt > 3.0f) {
            TakeScreenshot(shot);
            EndDrawing();
            break;
        }
        EndDrawing();
        if (max_seconds > 0 && rt > max_seconds) break;
    }

    CloseWindow();
    return 0;
}
