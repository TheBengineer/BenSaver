/*
 * main.c - command line, window, scene choice, fades, and rotation between scenes.
 * The scenes themselves are in scene_*.c; each one implements the Scene interface in scene.h.
 *
 * Without --scene, a random scene is picked at boot. With --screensaver (what the launcher
 * passes), the scene also changes at random each time one finishes. Otherwise a finished
 * scene restarts itself.
 *
 * Keys: ESC quits.
 * Flags: --scene NAME  --list  --screensaver  --seed N  --spiders N  --hud
 *        --windowed  --size WxH  --seconds N  --shot FILE  --shot-after N
 * Fullscreen (borderless, at desktop size) is the default; --windowed opens a window instead.
 */

#include "scene.h"
#include "rlgl.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int g_opt_spiders = 0;

#define FADE_SECS   3.0f   /* fade to black at the end of a run, and back in at the start */
#define SHOT_AFTER  3.0f   /* --shot waits this long so the scene has something on screen */

static const Scene *const SCENES[] = { &scene_tron, &scene_turing, &scene_life, &scene_grid };
#define NSCENES ((int)(sizeof SCENES / sizeof SCENES[0]))

static const Scene *find_scene(const char *name) {
    for (int i = 0; i < NSCENES; i++)
        if (!strcmp(SCENES[i]->name, name)) return SCENES[i];
    return NULL;
}

/* A random scene; avoids `avoid` so a rotation always changes the scene when it can. */
static const Scene *pick_random(const Scene *avoid) {
    if (NSCENES == 1) return SCENES[0];
    const Scene *s;
    do s = SCENES[rand() % NSCENES]; while (s == avoid);
    return s;
}

static void list_scenes(void) {
    for (int i = 0; i < NSCENES; i++) printf("%s\n", SCENES[i]->name);
}

int main(int argc, char **argv) {
    unsigned int seed = (unsigned int)time(NULL);
    int show_hud = 0, fullscreen = 1, screensaver = 0;
    int win_w = 1280, win_h = 720;
    float max_seconds = 0;
    float shot_after = SHOT_AFTER;
    const char *shot = NULL;
    const char *scene_name = NULL;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = (unsigned int)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--spiders") && i + 1 < argc) g_opt_spiders = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--scene") && i + 1 < argc) scene_name = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) max_seconds = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--shot-after") && i + 1 < argc) shot_after = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--hud")) show_hud = 1;
        else if (!strcmp(argv[i], "--screensaver")) screensaver = 1;
        else if (!strcmp(argv[i], "--fullscreen")) fullscreen = 1;
        else if (!strcmp(argv[i], "--windowed")) fullscreen = 0;
        else if (!strcmp(argv[i], "--size") && i + 1 < argc)
            sscanf(argv[++i], "%dx%d", &win_w, &win_h);
        else if (!strcmp(argv[i], "--list")) { list_scenes(); return 0; }
        else { fprintf(stderr, "unknown option: %s\n", argv[i]); return 2; }
    }

    srand(seed);
    const Scene *scene = NULL;
    if (scene_name) {
        scene = find_scene(scene_name);
        if (!scene) { fprintf(stderr, "unknown scene '%s' (see --list)\n", scene_name); return 2; }
    } else {
        scene = pick_random(NULL);
    }

    InitWindow(win_w, win_h, "BenSaver");
    if (fullscreen) ToggleBorderlessWindowed();   /* desktop-sized, no display mode change */
    SetTargetFPS(30);   /* 30 keeps the screensaver light; the motion is slow enough for it */

    scene->init((unsigned int)rand());
    float t = 0;          /* seconds into the current run of the scene */
    float elapsed = 0;    /* seconds since the window opened */

    while (!WindowShouldClose()) {
        float dt = fminf(GetFrameTime(), 0.05f);
        scene->update(dt);
        t += dt;
        elapsed += dt;

        /* the run is over: restart it, or, as a screensaver, move on to a random scene */
        if (t >= scene->length) {
            if (screensaver) scene = pick_random(scene);
            scene->init((unsigned int)rand());
            t = 0;
        }

        /* fade to black over the last few seconds of a run, and back in over the first few */
        float fade = 0;
        if (t > scene->length - FADE_SECS)
            fade = (t - (scene->length - FADE_SECS)) / FADE_SECS;
        if (t < FADE_SECS) fade = fmaxf(fade, 1.0f - t / FADE_SECS);

        BeginDrawing();
        ClearBackground((Color){ 4, 8, 14, 255 });
        scene->draw(t);
        if (fade > 0)
            DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(),
                          (Color){ 0, 0, 0, (unsigned char)(255 * fminf(fmaxf(fade, 0), 1)) });
        if (show_hud) {
            int fs = GetScreenHeight() / 40;
            int m = fs / 2;
            if (scene->hud) scene->hud(t);
            DrawText(TextFormat("scene %s", scene->name), m, GetScreenHeight() - fs - m, fs,
                     (Color){ 120, 220, 255, 255 });
            DrawFPS(m, m + fs + 4);
        }
        if (shot && elapsed > shot_after) {
            rlDrawRenderBatchActive();   /* flush queued draws (HUD text) so the capture has them */
            TakeScreenshot(shot);
            EndDrawing();
            break;
        }
        EndDrawing();
        if (max_seconds > 0 && elapsed > max_seconds) break;
    }

    CloseWindow();
    return 0;
}
