"""Generate the MatteFlow starter pack.

Stills are 1920x1080, 16-bit grayscale PNG (smooth gradients, no banding in luma wipes).
Animated mattes are 1280x720, 8-bit grayscale PNG frame sequences.

Every matte lives in its own folder:
    <Library>/<Name>/matte.json
    <Library>/<Name>/matte.png            (still / luma wipe)
    <Library>/<Name>/frames/0001.png ...  (animated matte)

Usage: python make_starter_mattes.py <library folder>
"""
import json
import sys
from datetime import date
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter

W, H = 1920, 1080
SW, SH = 1280, 720
rng = np.random.default_rng(7)


def grid(w=W, h=H):
    y, x = np.mgrid[0:h, 0:w].astype(np.float64)
    # normalised coords: x in [0,1], y in [0,1], plus aspect-correct centred coords
    u, v = (x + 0.5) / w, (y + 0.5) / h
    cx, cy = (x + 0.5 - w / 2) / h, (y + 0.5 - h / 2) / h
    return u, v, cx, cy


def norm(a):
    a = a - a.min()
    return a / max(a.max(), 1e-12)


def fractal_noise(w, h, octaves=6, base=0.012, seed=0):
    r = np.random.default_rng(seed)
    out = np.zeros((h, w))
    amp, total = 1.0, 0.0
    for o in range(octaves):
        sigma = 1.0 / (base * (2 ** o))
        n = gaussian_filter(r.standard_normal((h, w)), sigma=max(sigma / 4, 0.6), mode="wrap")
        out += amp * norm(n)
        total += amp
        amp *= 0.5
    return norm(out / total)


def stills():
    u, v, cx, cy = grid()
    ang = np.arctan2(cx, -cy)  # 0 at 12 o'clock, clockwise
    r = np.hypot(cx, cy)
    rmax = np.hypot(W / 2 / H, 0.5)
    m = {}
    m["Linear Wipe Left"] = u
    m["Linear Wipe Down"] = v
    m["Diagonal Wipe"] = norm(u * W + v * H)
    m["Iris Open"] = r / rmax
    m["Clock Wipe"] = (ang % (2 * np.pi)) / (2 * np.pi)
    m["Barn Doors"] = np.abs(u - 0.5) * 2
    m["Venetian Blinds"] = norm(((v * 12) % 1.0) * 0.85 + v * 0.15)
    # diamond tiles that open from left to right
    tile = 9
    tx, ty = cx * tile, cy * tile
    d = np.abs(tx - np.round(tx)) + np.abs(ty - np.round(ty))
    m["Diamond Tiles"] = norm(d * 0.55 + u * 0.75)
    # spiral
    m["Spiral"] = norm(((ang / (2 * np.pi)) + r * 2.2) % 1.0 * 0.5 + r / rmax * 0.5)
    # star burst
    rays = 0.5 + 0.5 * np.cos(ang * 9)
    m["Star Burst"] = norm(r / rmax + rays * 0.18)
    # organic clouds
    m["Smoke Clouds"] = fractal_noise(W, H, seed=3)
    # cloudy wipe: left-to-right with an organic edge
    m["Organic Wipe"] = norm(u * 1.0 + (fractal_noise(W, H, seed=5) - 0.5) * 0.45)
    # halftone dots growing
    cell = 40.0
    gx, gy = (np.arange(W)[None, :] + 0.5), (np.arange(H)[:, None] + 0.5)
    dx = (gx % cell) - cell / 2
    dy = (gy % cell) - cell / 2
    dot = np.hypot(dx, dy) / (cell * 0.7071)
    m["Halftone Dots"] = norm(dot * 0.6 + u * 0.5)
    # hexagon cells that pop open from the centre outwards
    s = 9.0
    px, py = cx * s, cy * s
    rx, ry = 1.0, 1.7320508
    ax, ay = np.mod(px, rx) - rx / 2, np.mod(py, ry) - ry / 2
    bx, by = np.mod(px - rx / 2, rx) - rx / 2, np.mod(py - ry / 2, ry) - ry / 2
    use_a = (ax * ax + ay * ay) < (bx * bx + by * by)
    gx_, gy_ = np.where(use_a, ax, bx), np.where(use_a, ay, by)
    hexd = np.maximum(np.abs(gx_) * 0.5 + np.abs(gy_) * 0.8660254, np.abs(gx_))  # 0..0.5
    idx, idy = (px - gx_) / s, (py - gy_) / s
    cell_r = np.hypot(idx, idy) / rmax
    m["Hex Grid"] = norm(cell_r * 0.75 + hexd * 0.5)
    return m


def anim_ink(n=40):
    base = fractal_noise(SW, SH, octaves=5, base=0.02, seed=11)
    _, _, cx, cy = grid(SW, SH)
    r = np.hypot(cx + 0.1, cy - 0.05)
    field = norm(r * 1.3 + base * 0.9)
    frames = []
    for i in range(n):
        t = i / (n - 1)
        thr = -0.05 + t * 1.15
        f = np.clip((thr - field) / 0.035, 0, 1)
        frames.append(f)
    return frames


def anim_brush(n=40):
    strokes = 7
    _, v, _, _ = grid(SW, SH)
    u = (np.arange(SW)[None, :] + 0.5) / SW
    tex = fractal_noise(SW, SH, octaves=4, base=0.03, seed=21)
    frames = []
    for i in range(n):
        t = i / (n - 1)
        f = np.zeros((SH, SW))
        for k in range(strokes):
            band_c = (k + 0.5) / strokes
            wob = 0.02 * np.sin(u * 9 + k * 1.7)
            dv = np.abs(v - band_c - wob)
            inband = np.clip((0.78 / strokes - dv) / (0.10 / strokes), 0, 1)
            start = k / strokes * 0.55
            head = np.clip((t - start) / 0.45, 0, 1) * 1.15
            x = u if k % 2 == 0 else 1 - u
            reach = np.clip((head - x - (tex - 0.5) * 0.12) / 0.04, 0, 1)
            f = np.maximum(f, inband * reach)
        f = np.clip(f - (tex - 0.5) * 0.25 * (1 - f) * (f > 0.02), 0, 1)
        if i == n - 1:
            f[:] = 1.0
        frames.append(f)
    return frames


def anim_bubbles(n=40, count=140):
    xs = rng.uniform(-60, SW + 60, count)
    ys = rng.uniform(-60, SH + 60, count)
    delay = np.sort(rng.uniform(0, 0.7, count))
    rmax = rng.uniform(170, 380, count)
    gy, gx = np.mgrid[0:SH, 0:SW]
    frames = []
    for i in range(n):
        t = 0.84 * i / (n - 1)
        f = np.zeros((SH, SW))
        for k in range(count):
            p = np.clip((t - delay[k]) / (1.0 - delay[k]), 0, 1)
            if p <= 0:
                continue
            rad = rmax[k] * (p ** 1.6)
            d = np.hypot(gx - xs[k], gy - ys[k])
            f = np.maximum(f, np.clip((rad - d) / 3.0, 0, 1))
        if i == n - 1:
            f[:] = 1.0
        frames.append(f)
    return frames


def write_still(lib, name, arr, tags):
    d = lib / name
    d.mkdir(parents=True, exist_ok=True)
    a16 = np.round(np.clip(norm(arr), 0, 1) * 65535).astype(np.uint16)
    Image.fromarray(a16).save(d / "matte.png")
    meta = {"name": name, "type": "still", "width": W, "height": H, "frames": 1,
            "tags": tags, "source": "MatteFlow starter pack", "added": str(date.today())}
    (d / "matte.json").write_text(json.dumps(meta, indent=2))


def write_seq(lib, name, frames, tags):
    d = lib / name
    fd = d / "frames"
    fd.mkdir(parents=True, exist_ok=True)
    for i, f in enumerate(frames):
        Image.fromarray(np.round(np.clip(f, 0, 1) * 255).astype(np.uint8)).save(fd / f"{i + 1:04d}.png", optimize=True)
    meta = {"name": name, "type": "sequence", "width": SW, "height": SH, "frames": len(frames),
            "tags": tags, "source": "MatteFlow starter pack", "added": str(date.today())}
    (d / "matte.json").write_text(json.dumps(meta, indent=2))


def main():
    lib = Path(sys.argv[1] if len(sys.argv) > 1 else "mattes")
    lib.mkdir(parents=True, exist_ok=True)
    tagmap = {
        "Linear Wipe Left": ["wipe", "basic"], "Linear Wipe Down": ["wipe", "basic"],
        "Diagonal Wipe": ["wipe", "basic"], "Iris Open": ["shape", "basic"],
        "Clock Wipe": ["shape"], "Barn Doors": ["wipe"], "Venetian Blinds": ["pattern"],
        "Diamond Tiles": ["pattern"], "Spiral": ["shape"], "Star Burst": ["shape"],
        "Smoke Clouds": ["organic"], "Organic Wipe": ["organic", "wipe"],
        "Halftone Dots": ["pattern"], "Hex Grid": ["pattern"],
    }
    for name, arr in stills().items():
        write_still(lib, name, arr, tagmap.get(name, []))
        print("still", name)
    write_seq(lib, "Ink Bloom", anim_ink(), ["organic", "ink"])
    print("anim Ink Bloom")
    write_seq(lib, "Brush Strokes", anim_brush(), ["paint"])
    print("anim Brush Strokes")
    write_seq(lib, "Bubble Pop", anim_bubbles(), ["shape", "playful"])
    print("anim Bubble Pop")


if __name__ == "__main__":
    main()
