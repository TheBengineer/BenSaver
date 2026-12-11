/*
 * scene_tron.c - Tron-style spiders weaving a hanging web, drawn as vector lines.
 *
 * The plane (y = 0) is a glowing grid that spiders walk on. Threads hang below it.
 * A spider works a thread from the top: each commit adds a node on the plane at the
 * spider's position and the whole thread drops one link. When a spider walks to a new
 * thread it can drag a sagging strand behind it, which joins the old thread to the new one.
 *
 * Each cycle lasts CYCLE_SECS. A fixed budget limits how many threads are started per
 * cycle. Near the end the screen fades to black, the web restarts from a fresh
 * pre-generated state, and it fades back in.
 *
 * Fabric: nodes are verlet points, edges are springs, and the plane anchors are pinned.
 *
 * This file is only the Tron scene. Options, window and scene choice are in main.c.
 */

#include "scene.h"
#include "raymath.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_NODES       8192
#define MAX_EDGES       16384
#define MAX_THREADS     2048
#define MAX_CHAIN       96
#define MAX_SPIDERS     20
#define MIN_SPIDERS     8
#define PLANE_HALF      22.0f
#define GRID_STEP       2.0f
#define WEB_DEPTH       100.0f
#define GRAVITY         (-4.0f)
#define DAMPING         0.985f
#define SPRING_ITERS    6
#define SUBSTEPS        3
#define SPIDER_SPEED    4.0f
#define PREGEN_SECS     40.0f
#define SIM_DT          (1.0f / 30.0f)
#define NODE_CAP        (MAX_NODES - 128)
#define EDGE_CAP        (MAX_EDGES - 128)
#define THREAD_CAP      (MAX_THREADS - 32)
#define THREAD_BUDGET   20      /* most threads started in one cycle */
#define THREAD_BASE     4      /* threads allowed right away, so the web starts out populated */
#define THREAD_RATE     0.02f    /* extra threads allowed per second: about one every 100 seconds */
#define THREAD_MIN      4       /* lower bound: at least this many threads are always allowed */
#define DRAG_CHANCE     0.7f    /* chance a finished spider drags a strand to its next thread */
#define DRAG_RADIUS     12.0f
#define CROSS_RADIUS    16.0f   /* how far a cross-strand reaches across the plane */
#define CROSS_NEAR      4       /* nearest threads a new thread considers for cross-strands */
#define CROSS_CHANCE   0.6f    /* chance per nearby thread that a cross-strand is made */
#define CROSS_MAX       6       /* most strands one thread takes on */
#define COMMIT_CROSS    0.4f    /* chance a commit also strands the thread to its neighbours */
#define CYCLE_SECS      600.0f  /* 10 minutes, then fade out and restart */
#define FADE_SECS       3.0f
#define PI_F            3.14159265f
#define ENERGY_CAP      12.0f   /* most energy one thread's bead can hold */
#define ENERGY_FAST     0.35f   /* commit timer multiplier when a commit is fed by energy */
#define CARRY_CHANCE    0.5f    /* chance a leaving spider takes energy along */

typedef struct { Vector3 p, pp; int pinned; float born; } Node;
typedef struct { int a, b; float rest; } Edge;
typedef struct {
    int nodes[MAX_CHAIN];
    int count;
    int target_len;
    int owner;             /* spider working it, or -1 when open */
    int links;             /* strands joining this thread to others */
    float energy;          /* green energy bead at the top; spends one unit per fast commit */
    float flow;            /* 0..1 phase of energy dots climbing the thread */
} Thread;  /* nodes[count-1] is the top */

enum { S_WALK, S_WORK, S_IDLE };

typedef struct {
    Vector3 pos, target;
    float heading;
    int state;
    int thread;            /* thread being worked, or -1 */
    int drag_from;         /* node a strand is trailing from while walking, or -1 */
    float timer;           /* seconds until the next commit */
    Vector3 foot[4], foot_from[4], foot_goal[4];
    float step[4];         /* 0..1 while a leg is lifting; 1 = planted */
    int next_group;        /* which diagonal pair steps next */
    float pitch;           /* body tilt, radians; positive dips the head toward the thread */
    float spin;            /* 0..1, builds with recent commits and decays; drives the sway */
    int resume;            /* open thread this spider is walking to, or -1 */
    int prev;              /* thread it last left, for drag strands */
    float carry;           /* energy carried to the next thread */
    int force_new;         /* idle with nothing open: start a new thread even past the pace */
} Spider;

static Node   g_nodes[MAX_NODES];
static Edge   g_edges[MAX_EDGES];
static Thread g_threads[MAX_THREADS];
static Spider g_spiders[MAX_SPIDERS];
static int    g_nnodes, g_nedges, g_nthreads, g_nspiders, g_cycle_threads;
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

static Vector3 random_plane_point_near(Vector3 c, float r) {
    float ang = randf(0, 2 * PI_F), dist = randf(6.0f, r);
    return V3(clampf(c.x + cosf(ang) * dist, -PLANE_HALF + 3, PLANE_HALF - 3), 0,
              clampf(c.z + sinf(ang) * dist, -PLANE_HALF + 3, PLANE_HALF - 3));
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

/* a sagging strand between two existing nodes, through one free midpoint node */
static void join_nodes(int a, int b) {
    Vector3 pa = g_nodes[a].p, pb = g_nodes[b].p;
    float sag = 1.0f + 0.3f * Vector3Distance(pa, pb);
    Vector3 m = V3((pa.x + pb.x) * 0.5f, clampf((pa.y + pb.y) * 0.5f - sag, -WEB_DEPTH + 1, 0),
                   (pa.z + pb.z) * 0.5f);
    int mid = add_node(m, 0);
    add_edge(a, mid);
    add_edge(mid, b);
}

static int top_node(int ti) {
    return g_threads[ti].nodes[g_threads[ti].count - 1];
}

/* strands a thread to the nearest other open-ish threads on the plane, so the web knots up */
static void cross_link(int ti) {
    if (g_threads[ti].links >= CROSS_MAX) return;
    if (g_nnodes + 1 >= NODE_CAP || g_nedges + 2 > EDGE_CAP) return;
    Vector3 c = g_nodes[top_node(ti)].p;
    int near[CROSS_NEAR];
    float nd[CROSS_NEAR];
    for (int k = 0; k < CROSS_NEAR; k++) { near[k] = -1; nd[k] = 1e30f; }
    for (int j = 0; j < g_nthreads; j++) {
        if (j == ti || g_threads[j].links >= CROSS_MAX) continue;
        Vector3 p = g_nodes[top_node(j)].p;
        float dx = p.x - c.x, dz = p.z - c.z;
        float d = dx * dx + dz * dz;
        if (d > CROSS_RADIUS * CROSS_RADIUS) continue;
        for (int k = 0; k < CROSS_NEAR; k++) {   /* insert into the sorted nearest list */
            if (d < nd[k]) {
                for (int m = CROSS_NEAR - 1; m > k; m--) { near[m] = near[m - 1]; nd[m] = nd[m - 1]; }
                near[k] = j; nd[k] = d;
                break;
            }
        }
    }
    for (int k = 0; k < CROSS_NEAR; k++) {
        if (near[k] < 0 || g_threads[ti].links >= CROSS_MAX) break;
        if (g_nnodes + 1 >= NODE_CAP || g_nedges + 2 > EDGE_CAP) break;
        if (randf(0, 1) >= CROSS_CHANCE) continue;
        join_nodes(top_node(ti), top_node(near[k]));
        g_threads[ti].links++;
        g_threads[near[k]].links++;
    }
}

/* starts a thread with a pinned top node; counts against the cycle budget */
static int new_thread(int top) {
    Thread *t = &g_threads[g_nthreads];
    t->nodes[0] = top;
    t->count = 1;
    t->target_len = 30 + randi(31);
    t->owner = -1;
    t->links = 0;
    t->energy = 0;
    t->flow = 0;
    g_cycle_threads++;
    return g_nthreads++;
}

/* thread pacing: a small starting allowance, then a steady trickle, capped per cycle */
static int thread_allowed(void) {
    float allowed = THREAD_BASE + THREAD_RATE * g_time;
    if (allowed < THREAD_MIN) allowed = THREAD_MIN;
    if (allowed > THREAD_BUDGET) allowed = THREAD_BUDGET;
    return g_cycle_threads < (int)allowed;
}

/* time until the next commit: often a few seconds, sometimes a quick burst */
static float next_commit_delay(void) {
    return randf(0, 1) < 0.3f ? randf(0.4f, 1.2f) : randf(2.0f, 4.0f);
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

/* a spider hands its carried energy to the thread it has just reached */
static void deposit(Spider *s, int ti) {
    Thread *t = &g_threads[ti];
    t->energy = fminf(ENERGY_CAP, t->energy + s->carry);
    s->carry = 0;
}

/* an open thread still has room to drop one more link */
static int thread_has_room(const Thread *t) {
    return t->count < MAX_CHAIN - 1 && g_nodes[t->nodes[0]].p.y - 1.0f > -WEB_DEPTH + 1.0f;
}

/* idle spider: walk to the nearest open thread and resume working on it */
static void spider_go_open(Spider *s) {
    int me = (int)(s - g_spiders);
    int best = -1;
    float bd = 1e30f;
    for (int i = 0; i < g_nthreads; i++) {
        Thread *t = &g_threads[i];
        if (t->owner >= 0 || !thread_has_room(t)) continue;
        Vector3 top = g_nodes[t->nodes[t->count - 1]].p;
        float dx = top.x - s->pos.x, dz = top.z - s->pos.z;
        float score = dx * dx + dz * dz - 4.0f * t->energy;   /* nearby and energetic wins */
        if (score < bd) { bd = score; best = i; }
    }
    if (best < 0) {                          /* nothing open: start a new thread, within the hard cap */
        if (g_cycle_threads < THREAD_BUDGET && g_nthreads < THREAD_CAP) {
            s->force_new = 1;
            s->resume = -1;                  /* keeps any drag strand: it joins the new thread on arrival */
            s->target = random_plane_point();
            s->state = S_WALK;
            return;
        }
        s->state = S_IDLE;
        return;
    }
    Vector3 top = g_nodes[g_threads[best].nodes[g_threads[best].count - 1]].p;
    g_threads[best].owner = me;
    s->resume = best;                        /* keeps any drag strand: it joins this thread on arrival */
    s->target = V3(top.x, 0, top.z);
    s->state = S_WALK;
}

/* after finishing a thread: walk to the next one, dragging a strand if chosen */
static void spider_next_target(Spider *s, int top) {
    s->drag_from = -1;
    if (!thread_allowed()) {                 /* over the thread limit: resume an open thread instead */
        spider_go_open(s);
        return;
    }
    if (top >= 0 && randf(0, 1) < DRAG_CHANCE) {
        s->drag_from = top;
        s->target = random_plane_point_near(s->pos, DRAG_RADIUS);
    } else {
        s->target = random_plane_point();
    }
    s->state = S_WALK;
}

static void spider_arrive(Spider *s) {
    if (s->resume >= 0) {                    /* walked to an open thread: resume it */
        s->thread = s->resume;
        s->resume = -1;
        deposit(s, s->thread);
        if (s->drag_from >= 0 && s->drag_from != top_node(s->thread)) {   /* the carried strand lands here */
            join_nodes(s->drag_from, top_node(s->thread));
            g_threads[s->prev].links++;
            g_threads[s->thread].links++;
        }
        s->drag_from = -1;
        s->timer = next_commit_delay();
        s->state = S_WORK;
        return;
    }
    int may_new = thread_allowed() || (s->force_new && g_cycle_threads < THREAD_BUDGET);
    s->force_new = 0;
    if (!may_new) {                          /* another spider took the last slot */
        spider_go_open(s);
        return;
    }
    int top = add_node(V3(s->pos.x, 0, s->pos.z), 1);   /* the spider hands over the plane node */
    s->thread = new_thread(top);
    g_threads[s->thread].owner = (int)(s - g_spiders);
    deposit(s, s->thread);

    if (s->drag_from >= 0) {                             /* join the strand to the old thread */
        join_nodes(s->drag_from, top);
        g_threads[s->prev].links++;          /* the strand joins two threads */
        g_threads[s->thread].links++;
        s->drag_from = -1;
    }
    cross_link(s->thread);                               /* and to the neighbouring threads */
    s->timer = randf(0.5f, 1.5f);
    s->state = S_WORK;
}

static void spider_finish(Spider *s) {
    Thread *t = &g_threads[s->thread];
    int top = t->nodes[t->count - 1];   /* stays pinned on the plane: the spider hands it over */
    t->owner = -1;                           /* open again: another spider may resume it */
    s->prev = s->thread;
    s->carry = (randf(0, 1) < CARRY_CHANCE) ? t->energy * 0.5f : 0.0f;   /* sometimes takes energy along */
    t->energy -= s->carry;
    s->thread = -1;
    spider_next_target(s, top);
}

/* one commit: the whole thread drops by a link, and a new node goes in at the top */
static void spider_commit(Spider *s) {
    Thread *t = &g_threads[s->thread];
    float L = randf(0.6f, 0.9f);
    if (g_nodes[t->nodes[0]].p.y - L < -WEB_DEPTH + 1.0f) {   /* no room left to drop */
        spider_finish(s);
        return;
    }
    int old_top = t->nodes[t->count - 1];
    g_nodes[old_top].pinned = 0;
    for (int i = 0; i < t->count; i++) {
        Node *n = &g_nodes[t->nodes[i]];
        n->p.y -= L;
        n->pp.y -= L;
    }
    int top = add_node(V3(s->pos.x + randf(-0.3f, 0.3f), 0, s->pos.z + randf(-0.3f, 0.3f)), 1);
    add_edge(old_top, top);
    t->nodes[t->count++] = top;
    if (randf(0, 1) < COMMIT_CROSS) cross_link(s->thread);   /* occasionally strand it again */
    s->timer = next_commit_delay();
    if (t->energy >= 1.0f) {                 /* fed by the bead: commit quickly */
        t->energy -= 1.0f;
        s->timer *= ENERGY_FAST;
    }
    s->spin = fminf(1.0f, s->spin + 0.35f);
    /* planned length reached: start a new thread if the limit allows, else keep growing this one */
    if (t->count >= t->target_len && thread_allowed()) spider_finish(s);
    else if (t->count >= MAX_CHAIN - 1) spider_finish(s);
    else if (t->count >= t->target_len) t->target_len = t->count + 1;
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
    /* tilt the head down while working; spin builds with commits and fades when idle */
    float tilt_target = (s->state == S_WORK) ? 0.35f : 0.0f;
    s->pitch += (tilt_target - s->pitch) * clampf(dt * 3.0f, 0, 1);
    s->spin *= clampf(1.0f - dt * 0.25f, 0, 1);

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
    } else if (s->state == S_WORK) {
        s->timer -= dt;
        if (s->timer <= 0.0f) spider_commit(s);
    } else if (thread_allowed()) {   /* idle spider: start a new thread, or resume an open one */
        spider_next_target(s, -1);
    } else {
        spider_go_open(s);
    }
    update_legs(s, dt);
}

static void spider_init(Spider *s) {
    memset(s, 0, sizeof(*s));
    s->pos = random_plane_point();
    s->heading = randf(-PI_F, PI_F);
    s->thread = -1;
    s->drag_from = -1;
    s->resume = -1;
    s->target = random_plane_point();
    s->state = S_WALK;
    for (int k = 0; k < 4; k++) {
        s->foot[k] = leg_ideal(s, k);
        s->foot_goal[k] = s->foot[k];
        s->foot_from[k] = s->foot[k];
        s->step[k] = 1.0f;
    }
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
    /* energy gathers in each thread, faster for larger and more linked threads; dots climb it */
    for (int i = 0; i < g_nthreads; i++) {
        Thread *t = &g_threads[i];
        t->energy = fminf(ENERGY_CAP, t->energy + (0.03f * t->count + 0.4f * t->links) * dt);
        t->flow = fmodf(t->flow + dt * (0.15f + 0.02f * t->count), 1.0f);
    }
    for (int i = 0; i < 3; i++) physics_step(dt / 3.0f);
    g_time += dt;
}

static void init_web(int nspiders) {
    g_nnodes = g_nedges = g_nthreads = g_cycle_threads = 0;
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

/* a body-local point -> world: roll about the forward axis, pitch about the side axis, then heading */
static Vector3 body_point(Vector3 l, float roll, float pitch, float h, Vector3 c) {
    float cr = cosf(roll), sr = sinf(roll);
    float x1 = l.x * cr - l.y * sr, y1 = l.x * sr + l.y * cr, z1 = l.z;
    float cp = cosf(pitch), sp = sinf(pitch);
    float y2 = y1 * cp - z1 * sp, z2 = z1 * cp + y1 * sp;
    float cs = cosf(h), sn = sinf(h);
    return V3(c.x + x1 * cs + z2 * sn, c.y + y2, c.z - x1 * sn + z2 * cs);
}

/* wireframe octahedron at body point c, with the same roll, pitch and heading as the body */
static void draw_oct(Vector3 c, float roll, float pitch, float h, float sx, float sy, float sz, Color col) {
    Vector3 loc[6] = { { sx, 0, 0 }, { -sx, 0, 0 }, { 0, sy, 0 }, { 0, -sy, 0 }, { 0, 0, sz }, { 0, 0, -sz } };
    Vector3 w[6];
    for (int i = 0; i < 6; i++)
        w[i] = body_point(loc[i], roll, pitch, h, c);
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

/* the strand a walking spider drags behind it: sags between its old node and the spider */
static void draw_drag(const Spider *s) {
    if (s->state != S_WALK || s->drag_from < 0) return;
    Vector3 a = g_nodes[s->drag_from].p;
    Vector3 b = V3(s->pos.x, 1.0f, s->pos.z);
    float sag = 0.25f * Vector3Distance(a, b) + 0.5f;
    Color col = { 200, 240, 255, 210 };
    Vector3 prev = a;
    for (int i = 1; i <= 16; i++) {
        float u = i / 16.0f;
        Vector3 p = Vector3Lerp(a, b, u);
        p.y -= sag * 4.0f * u * (1.0f - u);
        DrawLine3D(prev, p, col);
        prev = p;
    }
}

static void draw_spiders(void) {
    Color body = { 255, 150, 40, 255 };
    Color legc = { 255, 210, 110, 255 };
    for (int i = 0; i < g_nspiders; i++) {
        Spider *s = &g_spiders[i];
        draw_drag(s);
        float h = s->heading;
        Vector3 f = V3(sinf(h), 0, cosf(h));
        Vector3 sd = V3(cosf(h), 0, -sinf(h));
        Vector3 c = V3(s->pos.x, 1.2f, s->pos.z);
        float roll = s->spin * 0.3f * sinf(g_time * 5.0f + i);   /* sways more as it commits faster */
        float pitch = s->pitch;
        Vector3 abd = body_point(V3(0, 0, -1.5f), roll, pitch, h, c);
        Vector3 head = body_point(V3(0, 0, 1.0f), roll, pitch, h, c);
        draw_oct(abd, roll, pitch, h, 1.0f, 0.9f, 1.3f, body);    /* abdomen */
        draw_oct(head, roll, pitch, h, 0.6f, 0.5f, 0.6f, body);   /* head */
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

/* green energy: a bead at each thread's top, dots climbing the thread, and a dot on carrying spiders */
static void draw_energy(void) {
    Color green = { 80, 255, 140, 230 };
    for (int i = 0; i < g_nthreads; i++) {
        Thread *t = &g_threads[i];
        if (t->energy < 0.2f || t->count < 2) continue;
        Vector3 top = g_nodes[t->nodes[t->count - 1]].p;
        float r = 0.15f + 0.12f * sqrtf(t->energy);
        draw_oct(top, 0, 0, 0, r, r, r, green);            /* the bead at the top */
        for (int k = 0; k < 2; k++) {                       /* energy climbing from bottom to top */
            float u = fmodf(t->flow + 0.5f * k, 1.0f) * (t->count - 1);
            int lo = (int)u;
            if (lo > t->count - 2) lo = t->count - 2;
            float fr = u - lo;
            Vector3 a = g_nodes[t->nodes[lo]].p, b = g_nodes[t->nodes[lo + 1]].p;
            draw_cross(Vector3Lerp(a, b, fr), 0.22f, green);
        }
    }
    for (int i = 0; i < g_nspiders; i++) {
        Spider *s = &g_spiders[i];
        if (s->carry > 0.05f) draw_cross(V3(s->pos.x, 2.4f, s->pos.z), 0.3f, green);
    }
}

/* ---------- scene interface ---------- */

static Camera3D g_cam;

static int spider_count(void) {
    if (g_opt_spiders <= 0) return 3;
    return g_opt_spiders > MAX_SPIDERS ? MAX_SPIDERS : g_opt_spiders;
}

static void tron_init(unsigned int seed) {
    (void)seed;   /* main.c seeds rand() before the first init */
    init_web(spider_count());
    memset(&g_cam, 0, sizeof g_cam);
    g_cam.fovy = 50.0f;
    g_cam.projection = CAMERA_PERSPECTIVE;
    g_cam.up = V3(0, 1, 0);
}

static void tron_update(float dt) {
    if (web_full()) init_web(spider_count());   /* safety valve; the thread budget normally stops this first */
    sim_step(dt);
}

static void tron_draw(float t) {
    (void)t;
    /* slow orbit with a gentle bob, always above the plane looking into the web */
    float rt = (float)GetTime();
    float ang = rt * 0.035f + 0.3f * sinf(rt * 0.011f);
    /* keep the whole plane in view on any shape of screen: fovy is vertical, so narrow
       windows (portrait, 4:3, ...) need the camera pulled back to fit the width */
    float aspect = (float)GetScreenWidth() / (float)fmaxf(1.0f, (float)GetScreenHeight());
    float radius = 48.0f * fmaxf(1.0f, 1.5f / aspect);
    g_cam.position = V3(radius * cosf(ang), 22.0f + 4.0f * sinf(rt * 0.07f), radius * sinf(ang));
    g_cam.target = V3(0, -16, 0);

    BeginMode3D(g_cam);
    BeginBlendMode(BLEND_ADDITIVE);
    draw_plane();
    draw_web();
    draw_spiders();
    draw_energy();
    EndBlendMode();
    EndMode3D();
}

static void tron_hud(float t) {
    int fs = GetScreenHeight() / 40;   /* text scales with the window height */
    int m = fs / 2;
    DrawText(TextFormat("nodes %d | threads %d/%d | spiders %d | cycle %.0fs",
                        g_nnodes, g_cycle_threads, THREAD_BUDGET, g_nspiders, t),
             m, m, fs, (Color){ 120, 220, 255, 255 });
}

const Scene scene_tron = { "tron", CYCLE_SECS, tron_init, tron_update, tron_draw, tron_hud };
