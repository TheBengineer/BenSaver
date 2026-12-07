/*
 * scene.h - the interface every scene implements. main.c runs whichever scene is active;
 * each scene_*.c file defines one Scene. Scenes draw the whole screen themselves.
 */
#ifndef SCENE_H
#define SCENE_H

#include "raylib.h"

typedef struct Scene {
    const char *name;                  /* used by --scene and shown in --hud */
    float length;                      /* seconds per run; then fade out, and restart or rotate */
    void (*init)(unsigned int seed);   /* start a fresh run */
    void (*update)(float dt);          /* advance the simulation by dt seconds */
    void (*draw)(float t);             /* draw the full frame; t = seconds since init */
    void (*hud)(float t);              /* optional extra text for --hud (may be NULL) */
} Scene;

/* Set by main.c from --spiders before any scene is initialised. 0 means the scene's default. */
extern int g_opt_spiders;

extern const Scene scene_tron;
extern const Scene scene_turing;
extern const Scene scene_life;
extern const Scene scene_grid;

#endif
