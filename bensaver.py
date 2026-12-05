#!/usr/bin/env python3
"""BenSaver: a standalone fullscreen screensaver that visualizes system activity.

Scenes (cycled automatically, or pick one with --scene):
  pipeline  - packets flow between nodes; flow rate follows network throughput
  cores     - per-CPU-core load bars with sparks rising from busy cores
  swarm     - one particle per running process; size follows RSS, speed follows CPU

Any key press, mouse click, or significant mouse motion exits.
"""

import argparse
import math
import random
import sys
import time

import pygame

try:
    import psutil
except ImportError:  # keep running with synthetic data if psutil is missing
    psutil = None

SCENES = ["pipeline", "cores", "swarm"]
SCENE_SECONDS = 45
BG = (6, 10, 18)
ACCENT = [(64, 224, 208), (255, 107, 157), (255, 206, 84), (130, 170, 255)]


class Stats:
    """Samples system metrics once per call to sample(), at most every 0.5s."""

    def __init__(self):
        self.last = 0.0
        self.cpu_per_core = [0.0] * 8
        self.cpu_total = 0.0
        self.net_bps = 0.0
        self.procs = []  # list of (cpu_percent, rss_bytes)
        self._net_prev = None
        if psutil:
            psutil.cpu_percent(percpu=True)  # prime the counters
            self._net_prev = psutil.net_io_counters()
            self._proc_cache = []

    def sample(self, now):
        if now - self.last < 0.5:
            return
        self.last = now
        if not psutil:
            self.cpu_per_core = [random.random() * 100 for _ in self.cpu_per_core]
            self.cpu_total = sum(self.cpu_per_core) / len(self.cpu_per_core)
            self.net_bps = random.random() * 5e6
            self.procs = [(random.random() * 20, random.randint(1, 500) * 2**20) for _ in range(80)]
            return
        self.cpu_per_core = psutil.cpu_percent(percpu=True)
        self.cpu_total = sum(self.cpu_per_core) / max(1, len(self.cpu_per_core))
        net = psutil.net_io_counters()
        if self._net_prev:
            self.net_bps = ((net.bytes_recv + net.bytes_sent)
                            - (self._net_prev.bytes_recv + self._net_prev.bytes_sent)) / 0.5
        self._net_prev = net
        # Process scan is the expensive call; refresh it every ~3 seconds only.
        if now - getattr(self, "_proc_time", -10) > 3.0:
            self._proc_time = now
            procs = []
            for p in psutil.process_iter(["cpu_percent", "memory_info"]):
                try:
                    info = p.info
                    mem = info["memory_info"].rss if info["memory_info"] else 0
                    procs.append((info["cpu_percent"] or 0.0, mem))
                except (psutil.Error, KeyError):
                    continue
            self.procs = procs[:400]


class Pipeline:
    NAME = "pipeline"

    def __init__(self, w, h, stats):
        self.w, self.h, self.stats = w, h, stats
        self.nodes = []
        cols, rows = 5, 3
        for c in range(cols):
            for r in range(rows):
                x = w * (0.12 + 0.76 * c / (cols - 1))
                y = h * (0.2 + 0.6 * r / (rows - 1))
                self.nodes.append((x, y))
        self.packets = []  # [edge_from, edge_to, t, speed, color]
        self.spawn_acc = 0.0

    def update(self, dt):
        rate = min(40.0, 2.0 + self.stats.net_bps / 2e5)  # packets per second
        self.spawn_acc += rate * dt
        while self.spawn_acc >= 1:
            self.spawn_acc -= 1
            a = random.randrange(len(self.nodes))
            b = random.randrange(len(self.nodes))
            if a != b:
                self.packets.append([a, b, 0.0, random.uniform(0.4, 1.1), random.choice(ACCENT)])
        for p in self.packets:
            p[2] += dt * p[3]
        self.packets = [p for p in self.packets if p[2] < 1.0]

    def draw(self, surf, t):
        for i, (x1, y1) in enumerate(self.nodes):
            for j, (x2, y2) in enumerate(self.nodes):
                if j > i and abs(i - j) in (1, 3):
                    pygame.draw.line(surf, (22, 40, 60), (x1, y1), (x2, y2), 1)
        for x, y in self.nodes:
            pulse = 6 + 2 * math.sin(t * 2 + x * 0.01)
            pygame.draw.circle(surf, (30, 70, 90), (int(x), int(y)), int(pulse) + 4, 1)
            pygame.draw.circle(surf, (120, 220, 240), (int(x), int(y)), 4)
        for a, b, p, _, col in self.packets:
            x1, y1 = self.nodes[a]
            x2, y2 = self.nodes[b]
            x, y = x1 + (x2 - x1) * p, y1 + (y2 - y1) * p
            pygame.draw.circle(surf, col, (int(x), int(y)), 3)


class Cores:
    NAME = "cores"

    def __init__(self, w, h, stats):
        self.w, self.h, self.stats = w, h, stats
        self.sparks = []  # [x, y, vx, vy, life, color]

    def update(self, dt):
        for core_i, load in enumerate(self.stats.cpu_per_core):
            if load > 35 and random.random() < load / 400:
                x, y = self._bar_top(core_i, len(self.stats.cpu_per_core))
                self.sparks.append([x, y, random.uniform(-60, 60), random.uniform(-180, -60),
                                    1.0, random.choice(ACCENT)])
        for s in self.sparks:
            s[2] *= 0.98
            s[3] += 260 * dt  # gravity
            s[0] += s[2] * dt
            s[1] += s[3] * dt
            s[4] -= dt * 0.9
        self.sparks = [s for s in self.sparks if s[4] > 0]

    def _bar_top(self, i, n):
        margin = self.w * 0.08
        slot = (self.w - 2 * margin) / n
        return margin + slot * (i + 0.5), self.h * 0.85

    def draw(self, surf, t):
        cores = self.stats.cpu_per_core
        n = max(1, len(cores))
        margin = self.w * 0.08
        slot = (self.w - 2 * margin) / n
        bar_w = slot * 0.6
        base = self.h * 0.85
        max_h = self.h * 0.6
        font = pygame.font.Font(None, 28)
        pygame.draw.line(surf, (30, 50, 70), (margin, base), (self.w - margin, base), 1)
        for i, load in enumerate(cores):
            x = margin + slot * i + (slot - bar_w) / 2
            bh = max_h * load / 100.0
            col = ACCENT[0] if load < 60 else (ACCENT[2] if load < 85 else ACCENT[1])
            pygame.draw.rect(surf, (16, 28, 40), (x, base - max_h, bar_w, max_h), border_radius=6)
            pygame.draw.rect(surf, col, (x, base - bh, bar_w, bh), border_radius=6)
            label = font.render(f"{i}", True, (120, 140, 160))
            surf.blit(label, (x + bar_w / 2 - label.get_width() / 2, base + 8))
        for s in self.sparks:
            pygame.draw.circle(surf, s[5], (int(s[0]), int(s[1])), 2)
        total = font.render(f"CPU {self.stats.cpu_total:4.1f}%", True, (150, 200, 220))
        surf.blit(total, (margin, self.h * 0.08))


class Swarm:
    NAME = "swarm"

    def __init__(self, w, h, stats):
        self.w, self.h, self.stats = w, h, stats
        self.bodies = []  # [x, y, vx, vy, radius, color]
        self.count = 0

    def _sync(self):
        """Match one body per process: radius follows RSS, jitter follows CPU."""
        procs = self.stats.procs or [(random.random() * 10, 50 * 2**20)] * 60
        target = min(len(procs), 250)
        while len(self.bodies) < target:
            self.bodies.append([random.uniform(0, self.w), random.uniform(0, self.h),
                                0.0, 0.0, 3.0, random.choice(ACCENT), 0.0])
        del self.bodies[target:]
        for body, (cpu, rss) in zip(self.bodies, procs):
            mb = max(rss, 2**20) / 2**20
            body[4] = 2 + min(9.0, math.log2(mb + 1) * 1.1)  # radius
            body[6] = cpu  # CPU percent, drives jitter

    def update(self, dt):
        self._sync()
        cx, cy = self.w / 2, self.h / 2
        for b in self.bodies:
            jitter = 0.5 + b[6] / 5
            b[2] = max(-220, min(220, b[2] + random.uniform(-1, 1) * jitter))
            b[3] = max(-220, min(220, b[3] + random.uniform(-1, 1) * jitter))
            b[0] += b[2] * dt
            b[1] += b[3] * dt
            # gentle pull toward the centre so the swarm stays on screen
            b[2] += (cx - b[0]) * 0.05 * dt
            b[3] += (cy - b[1]) * 0.05 * dt
            if b[0] < 0 or b[0] > self.w:
                b[2] = -b[2]
                b[0] = max(0, min(self.w, b[0]))
            if b[1] < 0 or b[1] > self.h:
                b[3] = -b[3]
                b[1] = max(0, min(self.h, b[1]))

    def draw(self, surf, t):
        for b in self.bodies:
            x, y, r, col = int(b[0]), int(b[1]), b[4], b[5]
            pygame.draw.circle(surf, (col[0] // 4, col[1] // 4, col[2] // 4), (x, y), int(r * 2.2))
            pygame.draw.circle(surf, col, (x, y), int(r))


SCENE_CLASSES = {"pipeline": Pipeline, "cores": Cores, "swarm": Swarm}


def main():
    ap = argparse.ArgumentParser(description="BenSaver fullscreen screensaver")
    ap.add_argument("--scene", choices=SCENES, help="stay on one scene instead of cycling")
    ap.add_argument("--windowed", action="store_true", help="run in a window (for testing)")
    ap.add_argument("--size", default="1280x720", help="window size when --windowed")
    ap.add_argument("--fps", type=int, default=60)
    ap.add_argument("--seconds", type=float, default=0,
                    help="auto-exit after N seconds (0 = never; for testing)")
    args = ap.parse_args()

    pygame.init()
    flags = 0 if args.windowed else pygame.FULLSCREEN
    if args.windowed:
        w, h = (int(v) for v in args.size.lower().split("x"))
        screen = pygame.display.set_mode((w, h))
    else:
        screen = pygame.display.set_mode((0, 0), flags)
    pygame.display.set_caption("BenSaver")
    pygame.mouse.set_visible(False)
    w, h = screen.get_size()
    clock = pygame.time.Clock()

    stats = Stats()
    order = [args.scene] if args.scene else SCENES[:]
    idx = 0
    scene = SCENE_CLASSES[order[0]](w, h, stats)
    scene_start = time.monotonic()
    started = scene_start
    start_mouse = pygame.mouse.get_pos()
    idle_grace = time.monotonic() + 1.0  # ignore spurious input right after launch

    running = True
    while running:
        dt = min(clock.tick(args.fps) / 1000.0, 0.05)
        now = time.monotonic()
        if args.seconds and now - started > args.seconds:
            break

        for event in pygame.event.get():
            if event.type in (pygame.KEYDOWN, pygame.MOUSEBUTTONDOWN):
                if now > idle_grace:
                    running = False
            elif event.type == pygame.MOUSEMOTION and now > idle_grace:
                dx = event.pos[0] - start_mouse[0]
                dy = event.pos[1] - start_mouse[1]
                if abs(dx) + abs(dy) > 25:
                    running = False
            elif event.type == pygame.QUIT:
                running = False

        if not args.scene and now - scene_start > SCENE_SECONDS:
            idx = (idx + 1) % len(order)
            scene = SCENE_CLASSES[order[idx]](w, h, stats)
            scene_start = now

        stats.sample(now)
        scene.update(dt)

        screen.fill(BG)
        scene.draw(screen, now)
        pygame.display.flip()

    pygame.quit()


if __name__ == "__main__":
    sys.exit(main())
