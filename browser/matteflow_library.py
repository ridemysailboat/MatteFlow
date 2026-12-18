"""MatteFlow matte library: scanning, previews and importing.

Shared by the browser window (matteflow_browser.py) and the command line, so
Claude (or a script) can drop new mattes into the same library the plugin reads.

Library layout (the OFX plugin reads exactly this):
    <Library>/<Name>/matte.json            metadata written by MatteFlow (optional)
    <Library>/<Name>/matte.png             still matte -> luma wipe
    <Library>/<Name>/frames/0001.png ...   animated matte -> plays across the transition
    <Library>/<Something>.png              a loose image also works as a still matte

Where the library is:
    1. MATTEFLOW_LIBRARY environment variable, else
    2. first line of %APPDATA%/MatteFlow/library.txt (~/.config/MatteFlow on mac/linux), else
    3. ~/Documents/MatteFlow/Mattes
"""
from __future__ import annotations

import base64
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile
from datetime import date
from pathlib import Path

import numpy as np
from PIL import Image

IMAGE_EXT = {".png", ".jpg", ".jpeg", ".tif", ".tiff", ".bmp", ".tga", ".webp"}
VIDEO_EXT = {".mov", ".mp4", ".m4v", ".avi", ".mkv", ".webm", ".mxf", ".gif"}
PLUGIN_IMAGE_EXT = {".png", ".jpg", ".jpeg", ".bmp", ".tga"}  # what the plugin decodes directly

THUMB_W, THUMB_H = 640, 360
STRIP_W, STRIP_H, STRIP_MAX = 320, 180, 24
MAX_STILL_W = 4096
MAX_SEQ_W = 1920


# ----------------------------------------------------------------------------- locations

def config_dir() -> Path:
    if os.name == "nt":
        return Path(os.environ.get("APPDATA", Path.home() / "AppData" / "Roaming")) / "MatteFlow"
    return Path.home() / ".config" / "MatteFlow"


def documents_dir() -> Path:
    """The user's Documents folder. On Windows this asks the shell, like the plugin does, so the two
    agree when Documents has been moved (OneDrive, another drive)."""
    if os.name == "nt":
        try:
            import ctypes
            from ctypes import wintypes

            class GUID(ctypes.Structure):
                _fields_ = [("d1", wintypes.DWORD), ("d2", wintypes.WORD), ("d3", wintypes.WORD),
                            ("d4", ctypes.c_ubyte * 8)]

            fid = GUID(0xFDD39AD0, 0x238F, 0x46AF, (ctypes.c_ubyte * 8)(0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7))
            out = ctypes.c_wchar_p()
            if ctypes.windll.shell32.SHGetKnownFolderPath(ctypes.byref(fid), 0, None, ctypes.byref(out)) == 0:
                path = out.value
                ctypes.windll.ole32.CoTaskMemFree(out)
                if path:
                    return Path(path)
        except Exception:
            pass
    return Path.home() / "Documents"


def default_library() -> Path:
    env = os.environ.get("MATTEFLOW_LIBRARY")
    if env:
        return Path(env)
    cfg = config_dir() / "library.txt"
    if cfg.exists():
        line = cfg.read_text(encoding="utf-8-sig").strip().splitlines()
        if line and line[0].strip():
            return Path(line[0].strip())
    return documents_dir() / "MatteFlow" / "Mattes"


def save_library_location(path: Path) -> None:
    d = config_dir()
    d.mkdir(parents=True, exist_ok=True)
    (d / "library.txt").write_text(str(path), encoding="utf-8")


def find_ffmpeg() -> str | None:
    try:
        import imageio_ffmpeg  # bundled binary, preferred
        return imageio_ffmpeg.get_ffmpeg_exe()
    except Exception:
        return shutil.which("ffmpeg")


# ----------------------------------------------------------------------------- image helpers

def to_gray(img: Image.Image) -> np.ndarray:
    """Any PIL image -> float32 matte in [0,1]. Uses alpha when the image has a real alpha channel."""
    mode = img.mode
    if mode in ("I;16", "I;16B", "I;16L"):
        return np.asarray(img, dtype=np.float32) / 65535.0
    if mode == "I":
        a = np.asarray(img, dtype=np.float32)
        return a / (65535.0 if a.max() > 255 else 255.0)
    if mode == "F":
        return np.clip(np.asarray(img, dtype=np.float32), 0, 1)
    if mode == "P":
        img = img.convert("RGBA")
        mode = "RGBA"
    if mode in ("RGBA", "LA", "PA"):
        alpha = np.asarray(img.getchannel("A"), dtype=np.float32) / 255.0
        if alpha.min() < 0.98 and alpha.max() - alpha.min() > 0.05:
            return alpha
        img = img.convert("RGB")
        mode = "RGB"
    if mode == "L":
        return np.asarray(img, dtype=np.float32) / 255.0
    rgb = np.asarray(img.convert("RGB"), dtype=np.float32) / 255.0
    return rgb[..., 0] * 0.2126 + rgb[..., 1] * 0.7152 + rgb[..., 2] * 0.0722


def load_gray(path: Path) -> np.ndarray:
    with Image.open(path) as im:
        im.load()
        return to_gray(im)


def resize_gray(a: np.ndarray, w: int, h: int) -> np.ndarray:
    return np.asarray(Image.fromarray(a.astype(np.float32), mode="F").resize((w, h), Image.BILINEAR), dtype=np.float32)


def png_data_url(a8: np.ndarray) -> str:
    buf = io.BytesIO()
    Image.fromarray(a8).save(buf, format="PNG")
    return "data:image/png;base64," + base64.b64encode(buf.getvalue()).decode()


def save_gray16(a: np.ndarray, path: Path) -> None:
    Image.fromarray(np.round(np.clip(a, 0, 1) * 65535).astype(np.uint16)).save(path)


def save_gray8(a: np.ndarray, path: Path) -> None:
    Image.fromarray(np.round(np.clip(a, 0, 1) * 255).astype(np.uint8)).save(path)


def numbered(files: list[Path]) -> list[Path]:
    """Sort files by the last number in their name (frame_2 before frame_10)."""
    def key(p: Path):
        nums = re.findall(r"\d+", p.stem)
        return (int(nums[-1]) if nums else -1, p.name)
    return sorted(files, key=key)


def active_range(files: list[Path]) -> tuple[int, int]:
    """Indexes of the moving part of an animated matte, keeping one held frame at each end.
    Same rule as the plugin (Trim Holds): leading frames identical to the first frame and trailing
    frames identical to the last are skipped. Compares file sizes, then contents."""
    n = len(files)
    if n < 3:
        return 0, max(0, n - 1)

    def same(a: Path, b: Path) -> bool:
        try:
            return a.stat().st_size == b.stat().st_size and a.read_bytes() == b.read_bytes()
        except OSError:
            return False

    first = 0
    while first + 1 < n and same(files[first + 1], files[0]):
        first += 1
    last = n - 1
    while last - 1 > first and same(files[last - 1], files[n - 1]):
        last -= 1
    return (first, last) if last > first else (0, n - 1)


def _frame_mean(path: Path) -> float:
    with Image.open(path) as im:
        f = max(1, min(im.width, im.height) // 72)
        if f > 1:
            im = im.reduce(f)          # fast box shrink before measuring
        return float(to_gray(im).mean())


def sequence_plan(files: list[Path], trim_holds: bool = True, stop_at_peak: bool = True) -> dict:
    """Which frames of an animated matte play across the transition. Same rules as the plugin:
    trim held still frames at both ends, and for a round trip (goes to full and comes back, like a
    cover-and-reveal overlay) stop at the first frame of the peak so the transition ends on clip B."""
    first, last = active_range(files) if trim_holds else (0, max(0, len(files) - 1))
    plan = {"first": first, "last": last, "roundTrip": False}
    if not stop_at_peak or last - first < 2:
        return plan
    a, b = _frame_mean(files[first]), _frame_mean(files[last])
    step = max(1, (last - first) // 48)
    samples = [(i, abs(_frame_mean(files[i]) - a)) for i in range(first, last + 1, step)]
    peak, dev = max(samples, key=lambda s: s[1])
    if dev > 0.35 and abs(b - a) < dev * 0.4 and peak < last:
        stop, prev = peak, first
        for i, d in samples:
            if d >= dev * 0.97:
                stop = i
                break
            prev = i
        for i in range(prev + 1, stop):
            if abs(_frame_mean(files[i]) - a) >= dev * 0.97:
                stop = i
                break
        if stop > first:
            plan.update(last=stop, roundTrip=True)
    return plan


def safe_name(name: str) -> str:
    name = re.sub(r"[\\/:*?\"<>|]+", " ", name)
    name = re.sub(r"[_]+", " ", name)
    name = re.sub(r"\s+", " ", name).strip(" .")
    return name[:80] or "Matte"


# ----------------------------------------------------------------------------- library

class Library:
    def __init__(self, root: Path | None = None):
        self.root = Path(root) if root else default_library()

    # ---- favorites: a list of matte ids in <library>/.favorites.json
    def _fav_file(self) -> Path:
        return self.root / ".favorites.json"

    def favorites(self) -> set[str]:
        try:
            data = json.loads(self._fav_file().read_text(encoding="utf-8"))
            return {str(x) for x in data} if isinstance(data, list) else set()
        except Exception:
            return set()

    def _save_favorites(self, favs: set[str]) -> None:
        self.root.mkdir(parents=True, exist_ok=True)
        self._fav_file().write_text(json.dumps(sorted(favs, key=str.lower), indent=2, ensure_ascii=False), encoding="utf-8")

    def set_favorite(self, mid: str, on: bool) -> bool:
        favs = self.favorites()
        (favs.add if on else favs.discard)(mid)
        self._save_favorites(favs)
        return on

    # ---- scanning
    def _cache_dir(self) -> Path:
        d = self.root / ".cache"
        d.mkdir(parents=True, exist_ok=True)
        return d

    def resolve(self, mid: str) -> dict | None:
        p = self.root / mid
        if not p.exists():
            return None
        if p.is_file():
            if p.suffix.lower() not in PLUGIN_IMAGE_EXT:  # only list loose files the plugin can render
                return None
            return {"id": mid, "name": p.stem, "type": "still", "files": [p], "path": p, "meta": {}}
        meta = {}
        mj = p / "matte.json"
        if mj.exists():
            try:
                meta = json.loads(mj.read_text(encoding="utf-8"))
            except Exception:
                meta = {}
        for ext in PLUGIN_IMAGE_EXT:
            if (p / f"matte{ext}").exists():
                return {"id": mid, "name": meta.get("name", p.name), "type": "still",
                        "files": [p / f"matte{ext}"], "path": p, "meta": meta}
        fdir = p / "frames" if (p / "frames").is_dir() else p
        frames = numbered([f for f in fdir.iterdir() if f.is_file() and f.suffix.lower() in PLUGIN_IMAGE_EXT])
        if len(frames) >= 2:
            return {"id": mid, "name": meta.get("name", p.name), "type": "sequence",
                    "files": frames, "path": p, "meta": meta}
        if len(frames) == 1:
            return {"id": mid, "name": meta.get("name", p.name), "type": "still",
                    "files": frames, "path": p, "meta": meta}
        return None

    def scan(self) -> list[dict]:
        self.root.mkdir(parents=True, exist_ok=True)
        favs = self.favorites()
        out = []
        for p in sorted(self.root.iterdir(), key=lambda x: x.name.lower()):
            if p.name.startswith("."):
                continue
            m = self.resolve(p.name)
            if not m:
                continue
            meta = m["meta"]
            first = m["files"][0]
            w, h = meta.get("width"), meta.get("height")
            if not w:
                try:
                    with Image.open(first) as im:
                        w, h = im.size
                except Exception:
                    w = h = 0
            out.append({
                "id": m["id"], "name": m["name"], "type": m["type"],
                "frames": len(m["files"]) if m["type"] == "sequence" else 1,
                "width": w, "height": h,
                "tags": meta.get("tags", []), "source": meta.get("source", ""),
                "favorite": m["id"] in favs,
                "added": meta.get("added", time.strftime("%Y-%m-%d", time.localtime(p.stat().st_mtime))),
            })
        return out

    # ---- previews
    def preview(self, mid: str) -> dict:
        m = self.resolve(mid)
        if not m:
            raise FileNotFoundError(mid)
        stamp = str(max(f.stat().st_mtime for f in m["files"][:1] + m["files"][-1:])) + str(len(m["files"]))
        key = hashlib.sha1((mid + stamp + "|plan2").encode()).hexdigest()[:16]
        cache = self._cache_dir()
        if m["type"] == "still":
            cp = cache / f"{key}.thumb.png"
            if not cp.exists():
                a = resize_gray(load_gray(m["files"][0]), THUMB_W, THUMB_H)
                Image.fromarray(np.round(np.clip(a, 0, 1) * 255).astype(np.uint8)).save(cp)
            data = "data:image/png;base64," + base64.b64encode(cp.read_bytes()).decode()
            return {"id": mid, "type": "still", "image": data, "w": THUMB_W, "h": THUMB_H, "frames": 1, "cols": 1}
        plan = sequence_plan(m["files"])
        files = m["files"][plan["first"]:plan["last"] + 1]   # preview the part the plugin plays
        n = min(STRIP_MAX, len(files))
        pick = [files[round(i * (len(files) - 1) / (n - 1))] for i in range(n)]
        cols = 6
        rows = (n + cols - 1) // cols
        cp = cache / f"{key}.strip.png"
        if not cp.exists():
            sheet = np.zeros((rows * STRIP_H, cols * STRIP_W), np.uint8)
            for i, f in enumerate(pick):
                a = resize_gray(load_gray(f), STRIP_W, STRIP_H)
                r, c = divmod(i, cols)
                sheet[r * STRIP_H:(r + 1) * STRIP_H, c * STRIP_W:(c + 1) * STRIP_W] = np.round(np.clip(a, 0, 1) * 255)
            Image.fromarray(sheet).save(cp)
        data = "data:image/png;base64," + base64.b64encode(cp.read_bytes()).decode()
        return {"id": mid, "type": "sequence", "image": data, "w": STRIP_W, "h": STRIP_H,
                "frames": n, "cols": cols, "totalFrames": len(files)}

    # ---- edits
    def unique_name(self, name: str) -> str:
        name = safe_name(name)
        cand, i = name, 2
        existing = {p.name.lower() for p in self.root.iterdir()} if self.root.exists() else set()
        while cand.lower() in existing or any(cand.lower() + e in existing for e in IMAGE_EXT):
            cand = f"{name} {i}"
            i += 1
        return cand

    def rename(self, mid: str, new_name: str) -> str:
        m = self.resolve(mid)
        if not m:
            raise FileNotFoundError(mid)
        target = self.unique_name(new_name)
        p = self.root / mid
        favs = self.favorites()
        if p.is_file():
            p.rename(self.root / (target + p.suffix))
            if mid in favs:
                favs.discard(mid); favs.add(target + p.suffix); self._save_favorites(favs)
            return target + p.suffix
        p.rename(self.root / target)
        if mid in favs:
            favs.discard(mid); favs.add(target); self._save_favorites(favs)
        mj = self.root / target / "matte.json"
        meta = m["meta"] or {"type": m["type"]}
        meta["name"] = target
        mj.write_text(json.dumps(meta, indent=2), encoding="utf-8")
        return target

    def delete(self, mid: str) -> None:
        p = self.root / mid
        if not p.exists():
            return
        trash = self.root / ".trash"
        trash.mkdir(exist_ok=True)
        dest = trash / f"{int(time.time())}_{p.name}"
        shutil.move(str(p), str(dest))
        favs = self.favorites()
        if mid in favs:
            favs.discard(mid)
            self._save_favorites(favs)

    def set_tags(self, mid: str, tags: list[str]) -> None:
        m = self.resolve(mid)
        if not m or (self.root / mid).is_file():
            return
        meta = m["meta"] or {"name": m["name"], "type": m["type"]}
        meta["tags"] = [t.strip().lower() for t in tags if t.strip()]
        (self.root / mid / "matte.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")

    # ---- importing
    def import_paths(self, paths: list[str], source: str = "", tags: list[str] | None = None,
                     normalize: bool = True, progress=None) -> dict:
        """Import images, videos, image-sequence folders and .zip packs. Returns {added, skipped, errors}."""
        added, skipped, errors = [], [], []
        self.root.mkdir(parents=True, exist_ok=True)
        tags = tags or []

        def note(msg):
            if progress:
                progress(msg)

        for raw in paths:
            p = Path(raw)
            try:
                if not p.exists():
                    errors.append(f"{p.name}: not found")
                    continue
                if p.is_dir():
                    r = self._import_dir(p, source, tags, normalize, note)
                elif p.suffix.lower() == ".zip":
                    r = self._import_zip(p, source, tags, normalize, note)
                elif p.suffix.lower() in IMAGE_EXT:
                    note(f"Adding {p.name}")
                    r = {"added": [self._import_still(p, source, tags, normalize)], "skipped": [], "errors": []}
                elif p.suffix.lower() in VIDEO_EXT:
                    note(f"Converting {p.name} to frames")
                    r = {"added": [self._import_video(p, source, tags)], "skipped": [], "errors": []}
                else:
                    r = {"added": [], "skipped": [p.name], "errors": []}
                added += r["added"]
                skipped += r["skipped"]
                errors += r["errors"]
            except Exception as e:  # keep going with the rest
                errors.append(f"{p.name}: {e}")
        return {"added": added, "skipped": skipped, "errors": errors}

    def _write_meta(self, d: Path, meta: dict) -> None:
        (d / "matte.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")

    def _import_still(self, p: Path, source: str, tags: list[str], normalize: bool, name: str | None = None) -> str:
        a = load_gray(p)
        h, w = a.shape
        if w > MAX_STILL_W:
            nh = round(h * MAX_STILL_W / w)
            a, w, h = resize_gray(a, MAX_STILL_W, nh), MAX_STILL_W, nh
        if normalize:
            lo, hi = np.percentile(a, 0.05), np.percentile(a, 99.95)
            if hi - lo > 0.02:
                a = np.clip((a - lo) / (hi - lo), 0, 1)
        target = self.unique_name(name or p.stem)
        d = self.root / target
        d.mkdir(parents=True)
        save_gray16(a, d / "matte.png")
        self._write_meta(d, {"name": target, "type": "still", "width": w, "height": h, "frames": 1,
                             "tags": tags, "source": source or f"Imported from {p.name}",
                             "added": str(date.today())})
        return target

    def _import_frames(self, frames: list[Path], name: str, source: str, tags: list[str]) -> str:
        target = self.unique_name(name)
        d = self.root / target
        fd = d / "frames"
        fd.mkdir(parents=True)
        w = h = 0
        for i, f in enumerate(frames):
            a = load_gray(f)
            if a.shape[1] > MAX_SEQ_W:
                a = resize_gray(a, MAX_SEQ_W, round(a.shape[0] * MAX_SEQ_W / a.shape[1]))
            h, w = a.shape
            save_gray8(a, fd / f"{i + 1:04d}.png")
        self._write_meta(d, {"name": target, "type": "sequence", "width": w, "height": h,
                             "frames": len(frames), "tags": tags, "source": source,
                             "added": str(date.today())})
        return target

    def _import_video(self, p: Path, source: str, tags: list[str], name: str | None = None) -> str:
        ff = find_ffmpeg()
        if not ff:
            raise RuntimeError("ffmpeg not found, can't convert video mattes")
        probe = subprocess.run([ff, "-hide_banner", "-i", str(p)], capture_output=True, text=True,
                               errors="replace", **_no_window())
        info = probe.stderr
        has_alpha = bool(re.search(r"Video:.*\b(yuva\w*|rgba\w*|argb|bgra|abgr|gbrap\w*|ya8|ya16\w*)\b", info))
        scale = f"scale='min({MAX_SEQ_W},iw)':-2"
        vf = (f"alphaextract,{scale},format=gray" if has_alpha else f"{scale},format=gray")
        tmp = Path(tempfile.mkdtemp(prefix="matteflow_"))
        try:
            r = subprocess.run([ff, "-hide_banner", "-loglevel", "error", "-i", str(p), "-vf", vf,
                                str(tmp / "%04d.png")], capture_output=True, text=True, errors="replace",
                               **_no_window())
            frames = numbered(list(tmp.glob("*.png")))
            if not frames:
                raise RuntimeError("couldn't read any frames" + (f" ({r.stderr.strip()[:200]})" if r.stderr else ""))
            src = source or f"Imported from {p.name}"
            if has_alpha:
                src += " (alpha channel)"
            if len(frames) == 1:
                return self._import_still(frames[0], src, tags, True, name or p.stem)
            return self._import_frames(frames, name or p.stem, src, tags)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def _import_dir(self, p: Path, source, tags, normalize, note) -> dict:
        imgs = [f for f in p.iterdir() if f.is_file() and f.suffix.lower() in IMAGE_EXT]
        numbered_imgs = [f for f in imgs if re.search(r"\d{2,}", f.stem)]
        # a folder of numbered frames = one animated matte
        if len(numbered_imgs) >= 2 and len(numbered_imgs) >= 0.8 * len(imgs):
            note(f"Adding sequence {p.name}")
            return {"added": [self._import_frames(numbered(numbered_imgs), p.name, source or f"Imported from {p.name}", tags)],
                    "skipped": [], "errors": []}
        children = [str(c) for c in sorted(p.iterdir()) if not c.name.startswith(".")]
        return self.import_paths(children, source, tags, normalize, note)

    def _import_zip(self, p: Path, source, tags, normalize, note) -> dict:
        note(f"Unpacking {p.name}")
        tmp = Path(tempfile.mkdtemp(prefix="matteflow_zip_"))
        try:
            with zipfile.ZipFile(p) as z:
                for member in z.infolist():
                    name = member.filename
                    if name.startswith("__MACOSX") or "/." in "/" + name:
                        continue
                    dest = (tmp / name).resolve()
                    if not str(dest).startswith(str(tmp.resolve())):
                        continue  # ignore paths that try to escape the folder
                    if member.is_dir():
                        dest.mkdir(parents=True, exist_ok=True)
                    else:
                        dest.parent.mkdir(parents=True, exist_ok=True)
                        with z.open(member) as src, open(dest, "wb") as out:
                            shutil.copyfileobj(src, out)
            return self._import_dir(tmp, source or f"Imported from {p.name}", tags, normalize, note)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


def _no_window() -> dict:
    """Stop ffmpeg flashing a console window on Windows. stdin is closed explicitly because a
    windowed (PyInstaller --windowed) app has no valid stdin handle for the child to inherit."""
    if os.name == "nt":
        return {"creationflags": 0x08000000, "stdin": subprocess.DEVNULL}  # CREATE_NO_WINDOW
    return {"stdin": subprocess.DEVNULL}


# ----------------------------------------------------------------------------- CLI

def main(argv=None):
    import argparse
    ap = argparse.ArgumentParser(description="MatteFlow library tools")
    ap.add_argument("--library", help="library folder (default: the same one the plugin uses)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("list")
    s = sub.add_parser("import")
    s.add_argument("paths", nargs="+")
    s.add_argument("--source", default="")
    s.add_argument("--tags", default="")
    s.add_argument("--no-normalize", action="store_true")
    sub.add_parser("where")
    a = ap.parse_args(argv)
    lib = Library(Path(a.library) if a.library else None)
    if a.cmd == "where":
        print(lib.root)
    elif a.cmd == "list":
        for m in lib.scan():
            print(f"{m['type']:8} {m['frames']:4}f  {m['name']}")
    elif a.cmd == "import":
        tags = [t for t in a.tags.split(",") if t.strip()]
        r = lib.import_paths(a.paths, a.source, tags, not a.no_normalize, progress=lambda m: print("..", m))
        print(json.dumps(r, indent=2))


if __name__ == "__main__":
    main()
