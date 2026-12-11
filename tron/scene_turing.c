/*
 * scene_turing.c - a Turing machine running a small program. The upper view is the state
 * graph (a force-directed layout, one block per state, two output ports per block: one for
 * a 0 under the head, one for a 1). The camera follows the head to each new state. The lower
 * strip is the tape; it slides so the head stays in the middle.
 * Plan and details: docs/scenes/turing-machine.md
 */
#include "scene.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_STATES   5
#define HALT_STATE  -1          /* next-state value that stops the machine */
#define TAPE_LEN    4096           /* power of two: the tape wraps, indices are masked */
#define TAPE_MASK   (TAPE_LEN - 1)
#define TAPE_HOME   2048        /* the head starts here, in the middle of the tape */
#define STEP_SECS   0.55f       /* time per machine step */
#define HALT_PAUSE  3.0f        /* seconds to show a halted machine before the next program */
#define BLOCK_W     1.1f        /* block size in layout units */
#define BLOCK_H     0.5f
#define SEP_X       (BLOCK_W * 1.35f)   /* centres closer than this in x and y count as overlapping */
#define SEP_Y       (BLOCK_H * 1.7f)
#define ZOOM_FRAC   0.20f       /* pixels per layout unit, as a fraction of the smaller screen side */
#define FIT_FRAC    0.90f       /* the whole state graph must fit this fraction of the view */
#define LAYOUT_ITERS 300
#define SCENE_SECS  240.0f

typedef struct { int write, move, next; } Rule;     /* move -1 = left, +1 = right */
typedef struct { const char *name; int nstates; Rule rule[MAX_STATES][2]; } Program;

/* Programs, checked by simulation (docs/scenes/turing-machine.md). Columns: read 0, read 1.
   Busy beavers are the classic halting machines that write the most 1s for their state count. */
static const Program PROGRAMS[] = {
    { "Busy Beaver 2 (Rado 1962): 4 ones, halts", 2,
      { { { 1, +1, 1 }, { 1, -1, 1 } },
        { { 1, -1, 0 }, { 1, +1, HALT_STATE } } } },
    { "Busy Beaver 3 (Lin & Rado 1965): 6 ones, halts", 3,
      { { { 1, +1, 1 }, { 1, -1, 2 } },
        { { 1, -1, 0 }, { 1, +1, 1 } },
        { { 1, -1, 1 }, { 1, +1, HALT_STATE } } } },
    { "Busy Beaver 4 (Brady 1983): 13 ones, halts", 4,
      { { { 1, +1, 1 }, { 1, -1, 1 } },
        { { 1, -1, 0 }, { 0, -1, 2 } },
        { { 1, +1, HALT_STATE }, { 1, -1, 3 } },
        { { 1, +1, 3 }, { 0, +1, 0 } } } },
    { "Five-state halter (found by search): 8 ones, halts", 5,
      { { { 1, +1, 4 }, { 0, -1, 0 } },
        { { 0, +1, 0 }, { 0, -1, 2 } },
        { { 1, -1, 1 }, { 1, -1, 0 } },
        { { 1, -1, 1 }, { 1, +1, HALT_STATE } },
        { { 1, +1, 3 }, { 1, +1, 0 } } } },
    { "Five-state wanderer (found by search): 15 ones, never halts", 5,
      { { { 1, -1, 2 }, { 0, +1, 2 } },
        { { 0, +1, 0 }, { 1, -1, 4 } },
        { { 1, +1, 0 }, { 0, +1, 3 } },
        { { 0, -1, 4 }, { 1, -1, 3 } },
        { { 1, -1, 1 }, { 0, -1, 1 } } } },
};
#define NPROGRAMS ((int)(sizeof PROGRAMS / sizeof PROGRAMS[0]))

static const char *STATE_NAMES = "ABCDE";

/* ---- run state ---- */
static int   g_prog;                       /* index into PROGRAMS */
static int   g_state;                      /* current state, or HALT_STATE */
static int   g_head;                       /* head position on the tape */
static float g_head_draw;                  /* eased head position, for the tape strip */
static unsigned char g_tape[TAPE_LEN];
static int   g_steps;
static float g_step_timer;                 /* seconds until the next machine step */
static float g_halt_timer;                 /* > 0 while a halted machine is shown */
static int   g_last_from, g_last_sym;      /* the edge taken by the last step */
static float g_flash;                      /* 1 right after a step, fades to 0 */

/* ---- layout and camera (layout units) ---- */
static Vector2 g_node[MAX_STATES + 1];     /* states, then the HALT node at index nstates */
static Vector2 g_cam_pos, g_cam_target;

static float frand(float a, float b) { return a + (b - a) * ((float)rand() / (float)RAND_MAX); }

static int node_of(int state, int nstates) { return state == HALT_STATE ? nstates : state; }

/* Force-directed layout: states repel, connected nodes pull toward a rest length, and a weak
   pull keeps the graph centred. Then a separation pass pushes any overlapping blocks apart,
   so no two blocks overlap and the arrows into each block stay visible. */
static void layout(const Program *p) {
    int n = p->nstates + 1;
    Vector2 vel[MAX_STATES + 1] = { 0 };
    for (int i = 0; i < n; i++) {
        float a = 2.0f * 3.14159265f * (float)i / (float)n;
        g_node[i] = (Vector2){ 1.8f * cosf(a) + frand(-0.05f, 0.05f), 1.8f * sinf(a) + frand(-0.05f, 0.05f) };
    }
    for (int it = 0; it < LAYOUT_ITERS; it++) {
        Vector2 f[MAX_STATES + 1] = { 0 };
        for (int i = 0; i < n; i++)
            for (int j = i + 1; j < n; j++) {
                float dx = g_node[i].x - g_node[j].x, dy = g_node[i].y - g_node[j].y;
                float d = sqrtf(dx * dx + dy * dy) + 0.01f;
                float rep = 1.2f / (d * d);
                f[i].x += dx / d * rep; f[i].y += dy / d * rep;
                f[j].x -= dx / d * rep; f[j].y -= dy / d * rep;
            }
        for (int s = 0; s < p->nstates; s++)
            for (int sym = 0; sym < 2; sym++) {
                int a = node_of(s, p->nstates), b = node_of(p->rule[s][sym].next, p->nstates);
                if (a == b) continue;
                float dx = g_node[b].x - g_node[a].x, dy = g_node[b].y - g_node[a].y;
                float d = sqrtf(dx * dx + dy * dy) + 0.01f;
                float k = 0.2f * (d - 1.8f);
                f[a].x += dx / d * k; f[a].y += dy / d * k;
                f[b].x -= dx / d * k; f[b].y -= dy / d * k;
            }
        for (int i = 0; i < n; i++) {
            f[i].x -= 0.02f * g_node[i].x; f[i].y -= 0.02f * g_node[i].y;
            vel[i].x = (vel[i].x + f[i].x) * 0.8f;
            vel[i].y = (vel[i].y + f[i].y) * 0.8f;
            g_node[i].x += vel[i].x * 0.5f;
            g_node[i].y += vel[i].y * 0.5f;
        }
    }
    /* separation: push overlapping blocks apart along the axis of least overlap */
    for (int pass = 0; pass < 500; pass++) {
        int moved = 0;
        for (int i = 0; i < n; i++)
            for (int j = i + 1; j < n; j++) {
                float dx = g_node[j].x - g_node[i].x, dy = g_node[j].y - g_node[i].y;
                float ox = SEP_X - fabsf(dx), oy = SEP_Y - fabsf(dy);
                if (ox <= 0 || oy <= 0) continue;
                moved = 1;
                if (ox < oy) {
                    float push = (dx >= 0 ? 1.0f : -1.0f) * (ox * 0.5f + 0.01f);
                    g_node[i].x -= push; g_node[j].x += push;
                } else {
                    float push = (dy >= 0 ? 1.0f : -1.0f) * (oy * 0.5f + 0.01f);
                    g_node[i].y -= push; g_node[j].y += push;
                }
            }
        if (!moved) break;
    }
    /* centre the graph on the origin so the first camera position is sensible */
    float cx = 0, cy = 0;
    for (int i = 0; i < n; i++) { cx += g_node[i].x; cy += g_node[i].y; }
    cx /= n; cy /= n;
    for (int i = 0; i < n; i++) { g_node[i].x -= cx; g_node[i].y -= cy; }
}

static void start_program(int prog) {
    g_prog = prog;
    memset(g_tape, 0, sizeof g_tape);
    g_head = TAPE_HOME;
    g_head_draw = (float)TAPE_HOME;
    g_state = 0;
    g_steps = 0;
    g_halt_timer = 0;
    g_step_timer = STEP_SECS;          /* every step, including the first, takes STEP_SECS */
    g_flash = 0;
    layout(&PROGRAMS[prog]);
    g_cam_target = g_node[0];
    g_cam_pos = g_cam_target;
}

static void do_step(void) {
    const Program *p = &PROGRAMS[g_prog];
    int sym = g_tape[g_head & TAPE_MASK];
    Rule r = p->rule[g_state][sym];
    g_last_from = g_state;
    g_last_sym = sym;
    g_tape[g_head & TAPE_MASK] = (unsigned char)r.write;
    g_head += r.move;
    g_steps++;
    g_flash = 1.0f;
    g_state = r.next;
    g_cam_target = g_node[node_of(g_state, p->nstates)];
    if (g_state == HALT_STATE) g_halt_timer = HALT_PAUSE;
}

/* ---- scene interface ---- */

static void turing_init(unsigned int seed) {
    (void)seed;
    start_program(rand() % NPROGRAMS);
}

static void turing_update(float dt) {
    if (g_halt_timer > 0) {
        g_halt_timer -= dt;
        if (g_halt_timer <= 0) start_program((g_prog + 1) % NPROGRAMS);
    } else {
        g_step_timer -= dt;
        if (g_step_timer <= 0) {
            do_step();
            g_step_timer = STEP_SECS;
        }
    }
    /* ease the head along the tape and the camera toward the state block */
    g_head_draw += ((float)g_head - g_head_draw) * (1.0f - expf(-dt * 7.0f));
    g_cam_pos.x += (g_cam_target.x - g_cam_pos.x) * (1.0f - expf(-dt * 4.0f));
    g_cam_pos.y += (g_cam_target.y - g_cam_pos.y) * (1.0f - expf(-dt * 4.0f));
    g_flash = fmaxf(0.0f, g_flash - dt * 2.0f);
}

/* Point on the border of the block centred at tc, on the line towards `from`. */
static Vector2 block_edge(Vector2 tc, Vector2 from) {
    float vx = from.x - tc.x, vy = from.y - tc.y;
    float len = sqrtf(vx * vx + vy * vy) + 1e-6f;
    vx /= len; vy /= len;
    float tx = fabsf(vx) > 1e-6f ? (BLOCK_W * 0.5f) / fabsf(vx) : 1e9f;
    float ty = fabsf(vy) > 1e-6f ? (BLOCK_H * 0.5f) / fabsf(vy) : 1e9f;
    float d = fminf(tx, ty);
    return (Vector2){ tc.x + vx * d, tc.y + vy * d };
}

static Color sym_color(int sym, unsigned char alpha) {
    return sym == 0 ? (Color){ 0, 210, 255, alpha } : (Color){ 255, 170, 40, alpha };
}

static void draw_edge(int from_state, int sym, int active, float zoom) {
    const Program *p = &PROGRAMS[g_prog];
    int n = p->nstates;
    Rule r = p->rule[from_state][sym];
    int a = node_of(from_state, n), b = node_of(r.next, n);
    Vector2 ca = g_node[a], cb = g_node[b];
    float px = (sym == 0 ? -BLOCK_W * 0.25f : BLOCK_W * 0.25f);
    Vector2 start = { ca.x + px, ca.y + BLOCK_H * 0.5f };
    Vector2 ctrl, end;
    if (a == b) {                       /* self loop: from one bottom port, back to the other */
        ctrl = (Vector2){ ca.x, ca.y + BLOCK_H * 1.6f };     /* arc below, ports stay on the bottom edge */
        start = (Vector2){ ca.x - BLOCK_W * 0.25f, ca.y + BLOCK_H * 0.5f };
        end = (Vector2){ ca.x + BLOCK_W * 0.25f, ca.y + BLOCK_H * 0.5f };
        (void)start;
    } else {
        end = block_edge(cb, start);
        Vector2 mid = { (start.x + end.x) * 0.5f, (start.y + end.y) * 0.5f };
        float dx = end.x - start.x, dy = end.y - start.y;
        ctrl = (Vector2){ mid.x - dy * 0.18f, mid.y + dx * 0.18f };
    }
    unsigned char alpha = active ? (unsigned char)(120 + 135 * g_flash) : 90;
    float thick = (active ? 0.035f : 0.02f);
    Vector2 pts[3] = { start, ctrl, end };
    DrawSplineBezierQuadratic(pts, 3, thick, sym_color(sym, alpha));
    /* arrowhead at the end, pointing along the last part of the curve */
    float ax = end.x - ctrl.x, ay = end.y - ctrl.y;
    float al = sqrtf(ax * ax + ay * ay) + 1e-6f;
    ax /= al; ay /= al;
    float hs = 0.09f, hw = 0.045f;
    Vector2 tip = end;
    Vector2 base = { end.x - ax * hs, end.y - ay * hs };
    Vector2 l = { base.x - ay * hw, base.y + ax * hw };
    Vector2 rr = { base.x + ay * hw, base.y - ax * hw };
    DrawTriangle(tip, l, rr, sym_color(sym, alpha));
    (void)zoom;
}

static void turing_draw(float t) {
    (void)t;
    const Program *p = &PROGRAMS[g_prog];
    int W = GetScreenWidth(), H = GetScreenHeight();
    int tape_h = (int)fminf(fmaxf(H * 0.2f, 80.0f), 220.0f);
    int up_h = H - tape_h;
    float zoom = fminf((float)W, (float)up_h) * ZOOM_FRAC;   /* pixels per layout unit */
    {   /* zoom out further if the whole state graph would not fit the view */
        float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
        for (int i = 0; i <= p->nstates; i++) {
            x0 = fminf(x0, g_node[i].x - BLOCK_W * 0.5f); x1 = fmaxf(x1, g_node[i].x + BLOCK_W * 0.5f);
            y0 = fminf(y0, g_node[i].y - BLOCK_H * 0.5f); y1 = fmaxf(y1, g_node[i].y + BLOCK_H * 0.5f);
        }
        float fit = fminf(W * FIT_FRAC / (x1 - x0), up_h * FIT_FRAC / (y1 - y0));
        zoom = fminf(zoom, fit);
    }

    /* ---- upper view: state graph ---- */
    Camera2D cam = { 0 };
    cam.offset = (Vector2){ W * 0.5f, up_h * 0.5f };
    cam.target = g_cam_pos;
    cam.zoom = zoom;

    BeginScissorMode(0, 0, W, up_h);
    BeginMode2D(cam);
    for (int s = 0; s < p->nstates; s++)
        for (int sym = 0; sym < 2; sym++)
            draw_edge(s, sym, (s == g_last_from && sym == g_last_sym && g_flash > 0), zoom);
    for (int i = 0; i <= p->nstates; i++) {
        bool is_halt = (i == p->nstates);
        bool active = is_halt ? (g_state == HALT_STATE) : (g_state == i);
        Vector2 c = g_node[i];
        Rectangle r = { c.x - BLOCK_W * 0.5f, c.y - BLOCK_H * 0.5f, BLOCK_W, BLOCK_H };
        Color fill = active ? (Color){ 30, 50, 80, 255 } : (Color){ 12, 20, 34, 240 };
        DrawRectangleRec(r, fill);
        Color border = is_halt ? (Color){ 255, 80, 120, 255 } : (Color){ 80, 200, 255, 255 };
        if (active) border = (Color){ 255, 255, 255, 255 };
        DrawRectangleLinesEx(r, 0.02f, border);
        DrawCircleV((Vector2){ c.x - BLOCK_W * 0.25f, c.y + BLOCK_H * 0.5f }, 0.03f, sym_color(0, 255));
        DrawCircleV((Vector2){ c.x + BLOCK_W * 0.25f, c.y + BLOCK_H * 0.5f }, 0.03f, sym_color(1, 255));
    }
    EndMode2D();
    EndScissorMode();

    /* block text, placed in screen space from the camera transform */
    float fs_title = zoom * 0.17f, fs_row = zoom * 0.085f;
    for (int i = 0; i <= p->nstates; i++) {
        bool is_halt = (i == p->nstates);
        Vector2 sc = GetWorldToScreen2D(g_node[i], cam);
        if (is_halt) {
            const char *h = "HALT";
            DrawText(h, (int)(sc.x - MeasureText(h, (int)fs_title) * 0.5f),
                     (int)(sc.y - fs_title * 0.5f), (int)fs_title, (Color){ 255, 120, 150, 255 });
            continue;
        }
        char title[2] = { STATE_NAMES[i], 0 };
        DrawText(title, (int)(sc.x - MeasureText(title, (int)fs_title) * 0.5f),
                 (int)(sc.y - BLOCK_H * zoom * 0.5f + fs_row * 0.2f), (int)fs_title,
                 (Color){ 230, 245, 255, 255 });
        for (int sym = 0; sym < 2; sym++) {
            Rule r = p->rule[i][sym];
            const char *dir = r.move > 0 ? "R" : "L";
            char nm = (r.next == HALT_STATE) ? 'H' : STATE_NAMES[r.next];
            char buf[48];
            snprintf(buf, sizeof buf, "%d: write %d, %s, go %c", sym, r.write, dir, nm);
            int tw = MeasureText(buf, (int)fs_row);
            int ty = (int)(sc.y + zoom * 0.03f + sym * fs_row * 1.25f);
            DrawText(buf, (int)(sc.x - tw * 0.5f), ty, (int)fs_row, sym_color(sym, 255));
        }
    }

    /* ---- lower strip: tape ---- */
    DrawRectangle(0, up_h, W, tape_h, (Color){ 8, 12, 20, 255 });
    DrawRectangleLines(0, up_h, W, tape_h, (Color){ 40, 70, 100, 255 });
    float cs = tape_h * 0.46f;                        /* cell size */
    BeginScissorMode(0, up_h, W, tape_h);
    int first = (int)floorf(g_head_draw - (W * 0.5f) / cs) - 1;
    int last = (int)ceilf(g_head_draw + (W * 0.5f) / cs) + 1;
    float cy = up_h + tape_h * 0.5f;
    for (int k = first; k <= last; k++) {
        float x = W * 0.5f + ((float)k - g_head_draw) * cs;
        Rectangle cell = { x - cs * 0.45f, cy - cs * 0.45f, cs * 0.9f, cs * 0.9f };
        int sym = g_tape[k & TAPE_MASK];
        DrawRectangleRec(cell, sym ? (Color){ 255, 170, 40, 60 } : (Color){ 12, 22, 36, 255 });
        DrawRectangleLinesEx(cell, 2, sym_color(sym, 180));
        if (k == g_head) DrawRectangleLinesEx(cell, 4, (Color){ 255, 255, 255, 255 });
        char c[2] = { (char)('0' + sym), 0 };
        int fs = (int)(cs * 0.5f);
        DrawText(c, (int)(x - MeasureText(c, fs) * 0.5f), (int)(cy - fs * 0.5f), fs,
                 sym_color(sym, 255));
    }
    EndScissorMode();
    /* head marker above the strip's centre cell */
    float hx = W * 0.5f;
    DrawTriangle((Vector2){ hx, up_h + 16 }, (Vector2){ hx + 8, up_h + 4 }, (Vector2){ hx - 8, up_h + 4 },
                 (Color){ 255, 255, 255, 230 });

    /* top-left: program and step count */
    int fs_info = H / 40;
    char info[96];
    if (g_state == HALT_STATE)
        snprintf(info, sizeof info, "%s  halted after %d steps", p->name, g_steps);
    else
        snprintf(info, sizeof info, "%s  step %d  state %c", p->name, g_steps, STATE_NAMES[g_state]);
    DrawText(info, fs_info / 2, fs_info / 2, fs_info, (Color){ 120, 220, 255, 200 });
}

static void turing_hud(float t) {
    (void)t;
    int fs = GetScreenHeight() / 40;
    DrawText(TextFormat("head %d | camera %.2f,%.2f", g_head, g_cam_pos.x, g_cam_pos.y),
             fs / 2, fs / 2 + fs + 4, fs, (Color){ 120, 220, 255, 255 });
}

const Scene scene_turing = { "turing", SCENE_SECS, turing_init, turing_update, turing_draw, turing_hud };
