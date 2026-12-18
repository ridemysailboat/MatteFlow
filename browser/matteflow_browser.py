"""MatteFlow Browser: the window the plugin's "Open Matte Browser" button launches.

    MatteFlowBrowser.exe                      manage the library
    MatteFlowBrowser.exe --pick --result F    pick a matte; writes {"matte": id} to F and closes
                         [--current ID]       highlight the matte that's already in use
    MatteFlowBrowser.exe --import A B ...     add files/folders/zips/videos to the library and exit
                         [--source TEXT] [--tags a,b]
    MatteFlowBrowser.exe --serve 8765         dev mode: serve the UI to a normal web browser
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from matteflow_library import IMAGE_EXT, VIDEO_EXT, Library, save_library_location

APP_DIR = Path(getattr(sys, "_MEIPASS", Path(__file__).resolve().parent))
UI_FILE = APP_DIR / "ui" / "index.html"
STARTER_DIR = next((d for d in (APP_DIR / "starter_mattes", APP_DIR.parent / "mattes") if d.is_dir()), None)


def seed_starter_pack(lib: Library) -> None:
    """First run: copy the bundled starter mattes into an empty library."""
    lib.root.mkdir(parents=True, exist_ok=True)
    if any(p for p in lib.root.iterdir() if not p.name.startswith(".")):
        return
    if STARTER_DIR:
        for p in STARTER_DIR.iterdir():
            dest = lib.root / p.name
            if p.is_dir():
                shutil.copytree(p, dest, dirs_exist_ok=True)
            else:
                shutil.copy2(p, dest)


class Api:
    """Every public method is callable from the page (window.pywebview.api.* or /api/* in dev mode)."""

    def __init__(self, lib: Library, pick: bool, result: str | None, current: str | None):
        self._lib = lib
        self._pick = pick
        self._result = result
        self._current = current
        self._window = None
        self._lock = threading.Lock()

    # ---- state
    def get_state(self):
        return {"library": str(self._lib.root), "pick": self._pick, "current": self._current,
                "mattes": self._lib.scan(), "app": bool(self._window)}

    def get_preview(self, mid):
        return self._lib.preview(mid)

    # ---- library edits
    def rename(self, mid, name):
        with self._lock:
            return self._lib.rename(mid, name)

    def delete(self, mid):
        with self._lock:
            self._lib.delete(mid)
        return True

    def set_favorite(self, mid, on):
        with self._lock:
            return self._lib.set_favorite(mid, bool(on))

    def set_tags(self, mid, tags):
        with self._lock:
            self._lib.set_tags(mid, tags)
        return True

    def import_paths(self, paths, source="", tags=None):
        with self._lock:
            return self._lib.import_paths(paths, source, tags or [], progress=self._progress)

    def _progress(self, msg):
        if self._window:
            try:
                self._window.evaluate_js(f"window.MF && MF.progress({json.dumps(msg)})")
            except Exception:
                pass

    # ---- native dialogs
    def _dialog(self, kind, multiple=False):
        import webview
        fd = getattr(webview, "FileDialog", None)
        if kind == "folder":
            mode = fd.FOLDER if fd else webview.FOLDER_DIALOG
            return self._window.create_file_dialog(mode)
        mode = fd.OPEN if fd else webview.OPEN_DIALOG
        exts = ";".join("*" + e for e in sorted(IMAGE_EXT | VIDEO_EXT | {".zip"}))
        return self._window.create_file_dialog(mode, allow_multiple=multiple,
                                               file_types=(f"Mattes ({exts})", "All files (*.*)"))

    def import_files_dialog(self):
        if not self._window:
            return {"needPaths": True}
        paths = self._dialog("file", multiple=True)
        if not paths:
            return {"added": [], "skipped": [], "errors": []}
        return self.import_paths(list(paths))

    def import_folder_dialog(self):
        if not self._window:
            return {"needPaths": True}
        paths = self._dialog("folder")
        if not paths:
            return {"added": [], "skipped": [], "errors": []}
        return self.import_paths([paths[0]])

    def change_library_dialog(self):
        if not self._window:
            return None
        paths = self._dialog("folder")
        if not paths:
            return None
        self._lib.root = Path(paths[0])
        save_library_location(self._lib.root)
        return str(self._lib.root)

    def reveal(self, mid=None):
        target = self._lib.root / mid if mid else self._lib.root
        if not target.exists():
            target = self._lib.root
        if os.name == "nt":
            if target.is_file() or mid:
                subprocess.Popen(["explorer", "/select,", str(target)])
            else:
                os.startfile(str(target))  # noqa
        elif sys.platform == "darwin":
            subprocess.Popen(["open", "-R" if mid else "", str(target)])
        else:
            subprocess.Popen(["xdg-open", str(target if target.is_dir() else target.parent)])
        return True

    # ---- picking
    def choose(self, mid):
        if self._result:
            Path(self._result).write_text(json.dumps({"matte": mid, "library": str(self._lib.root)},
                                                     ensure_ascii=False), encoding="utf-8")
        self._close()
        return True

    def cancel(self):
        self._close()
        return True

    def _close(self):
        if self._window:
            threading.Timer(0.05, self._window.destroy).start()


# ----------------------------------------------------------------------------- drag and drop

def hook_drops(window, api: Api):
    """Files dropped onto the window are imported (needs pywebview 5+)."""
    try:
        from webview.dom import DOMEventHandler
    except Exception:
        return
    try:
        window.events.loaded.wait(15)
    except Exception:
        pass

    def on_drop(e):
        files = (e.get("dataTransfer") or {}).get("files") or []
        paths = [f.get("pywebviewFullPath") for f in files if f.get("pywebviewFullPath")]
        if not paths:
            return
        window.evaluate_js("window.MF && MF.progress('Adding dropped files')")
        r = api.import_paths(paths)
        window.evaluate_js(f"window.MF && MF.afterImport({json.dumps(r)})")

    try:
        window.dom.document.events.dragover += DOMEventHandler(lambda e: None, True, True)
        window.dom.document.events.drop += DOMEventHandler(on_drop, True, True)
    except Exception:
        pass


# ----------------------------------------------------------------------------- dev server

def serve(api: Api, port: int):
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def _send(self, code, body, ctype="application/json"):
            data = body if isinstance(body, bytes) else body.encode()
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            if self.path in ("/", "/index.html"):
                html = UI_FILE.read_text(encoding="utf-8").replace("<!--DEV-->", "<script>window.MF_DEV=1</script>")
                self._send(200, html, "text/html; charset=utf-8")
            else:
                self._send(404, b"not found", "text/plain")

        def do_POST(self):
            name = self.path.rsplit("/", 1)[-1]
            fn = getattr(api, name, None)
            if name.startswith("_") or not callable(fn):
                return self._send(404, json.dumps({"error": "no such method"}))
            n = int(self.headers.get("Content-Length") or 0)
            args = json.loads(self.rfile.read(n) or b"[]")
            try:
                self._send(200, json.dumps({"result": fn(*args)}))
            except Exception as e:
                self._send(500, json.dumps({"error": str(e)}))

    print(f"MatteFlow browser (dev) on http://127.0.0.1:{port}")
    ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()


# ----------------------------------------------------------------------------- main

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pick", action="store_true")
    ap.add_argument("--result")
    ap.add_argument("--current")
    ap.add_argument("--library")
    ap.add_argument("--serve", type=int)
    ap.add_argument("--import", dest="imports", nargs="+")
    ap.add_argument("--source", default="")
    ap.add_argument("--tags", default="")
    a = ap.parse_args()

    lib = Library(Path(a.library) if a.library else None)
    seed_starter_pack(lib)

    if a.imports:
        tags = [t.strip().lower() for t in a.tags.split(",") if t.strip()]
        r = lib.import_paths(a.imports, a.source, tags)
        text = json.dumps(r, indent=2, ensure_ascii=False)
        (lib.root / ".cache").mkdir(parents=True, exist_ok=True)
        (lib.root / ".cache" / "last_import.json").write_text(text, encoding="utf-8")
        if sys.stdout:
            print(text)
        sys.exit(1 if r["errors"] and not r["added"] else 0)
    api = Api(lib, a.pick, a.result, a.current)

    if a.serve:
        serve(api, a.serve)
        return

    import webview
    title = "MatteFlow · Choose a matte" if a.pick else "MatteFlow"
    window = webview.create_window(title, url=str(UI_FILE), js_api=api, width=1360, height=840,
                                   min_size=(980, 620), background_color="#0d0e10")
    api._window = window
    if a.pick:
        # come up in front of Resolve
        window.events.shown += lambda: _bring_to_front(window)
    webview.start(hook_drops, (window, api), private_mode=False)


def _bring_to_front(window):
    """Raise the picker above Resolve once it's shown.

    Don't use window.on_top here: pywebview runs this on a worker thread and its Windows backend sets
    the WinForms TopMost property directly from that thread. pythonnet holds the GIL during a .NET
    property set while Windows waits for the UI thread, which needs the GIL for pywebview's own
    activation handler: a deadlock (the window stays blank and "Not Responding"). ctypes calls
    release the GIL, so do it with plain Win32 calls instead."""
    if os.name != "nt":
        return
    try:
        import ctypes
        import time

        user32 = ctypes.windll.user32
        user32.FindWindowW.restype = ctypes.c_void_p
        user32.FindWindowW.argtypes = [ctypes.c_wchar_p, ctypes.c_wchar_p]
        user32.SetWindowPos.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int, ctypes.c_int,
                                        ctypes.c_int, ctypes.c_int, ctypes.c_uint]
        user32.SetForegroundWindow.argtypes = [ctypes.c_void_p]
        hwnd = user32.FindWindowW(None, window.title)
        if not hwnd:
            return
        flags = 0x0001 | 0x0002  # SWP_NOSIZE | SWP_NOMOVE
        user32.SetWindowPos(hwnd, ctypes.c_void_p(-1), 0, 0, 0, 0, flags)  # HWND_TOPMOST
        user32.SetForegroundWindow(hwnd)
        time.sleep(0.4)
        user32.SetWindowPos(hwnd, ctypes.c_void_p(-2), 0, 0, 0, 0, flags)  # HWND_NOTOPMOST
    except Exception:
        pass


if __name__ == "__main__":
    main()
