# MatteFlow

Luma wipes and animated matte transitions for DaVinci Resolve, with a matte browser you can preview in and add to.

Two parts:

- **The plugin** (`src/`): an OpenFX transition. Drop it between two clips like a dissolve. It renders on your NVIDIA card with CUDA, and falls back to the CPU if Resolve isn't using CUDA.
- **The browser** (`browser/`): the window that opens from the plugin's **Open Matte Browser** button. Every matte plays as a little transition, you can scrub and tweak a big preview, and you can add mattes from your drive.

Both read the same library folder: `Documents\MatteFlow\Mattes`. Anything you add there shows up in both.

## Download and install

For Windows 10/11 with DaVinci Resolve (tested with Resolve Studio 21):

1. Download **MatteFlow-Setup-1.4.0.exe** from [Releases](https://github.com/ridemysailboat/MatteFlow/releases/latest).
2. Close Resolve and run it. Windows may show **"Windows protected your PC"** because the installer isn't code-signed: click **More info**, then **Run anyway**.
3. Open Resolve: MatteFlow is under **Effects > Open FX > Transitions**. Drop it on a cut, then click **Open Matte Browser** in the Inspector to pick a matte.

With an NVIDIA RTX 20-series or newer card it renders with CUDA; other computers use the CPU automatically. The matte browser needs the Microsoft Edge WebView2 Runtime (already on Windows 11 and most Windows 10 PCs; the installer checks).

Everything below is for building it yourself.

## Build and install (Windows)

You need these installed once:

- Visual Studio 2022 with **Desktop development with C++**
- NVIDIA **CUDA Toolkit** 12.4 or newer (13.x is fine)
- **CMake** 3.24 or newer (Visual Studio's C++ workload includes one) and **Python** 3.10 or newer (3.12 is preferred for the browser build; it runs in its own `.venv`)
- Git is optional: `third_party/` has the OpenFX and stb sources the build needs

Then:

1. Open **x64 Native Tools Command Prompt for VS 2022**, `cd` into this folder, and run `build_windows.bat`.
2. Close Resolve. Right-click `install_windows.bat` and choose **Run as administrator**.
3. Open Resolve. MatteFlow is in **Effects > Open FX > Transitions** (search "MatteFlow" if you don't see it).

The build targets the graphics card in the machine you build on. To build for other cards too, add e.g. `-DCMAKE_CUDA_ARCHITECTURES="75;86;89;120"` to `build_windows.bat`. No NVIDIA card? Add `-DMATTEFLOW_CUDA=OFF`.

In Resolve, check **Preferences > System > Memory and GPU > GPU Processing Mode** is set to **CUDA** (or Auto). In OpenCL mode the plugin still works, on the CPU.

## Sharing it with another computer

Double-click `build_installer.bat` (it needs Inno Setup 6 as well: `winget install JRSoftware.InnoSetup`). It builds the plugin for every NVIDIA GPU that CUDA 13 supports and writes `dist\MatteFlow-Setup-1.4.0.exe`. Change the version number at the top of the script.

Copy that one file to the other computer and run it. It asks for administrator rights, asks you to close Resolve, installs into the OFX plugins folder, adds **MatteFlow Matte Browser** to the Start menu and an uninstaller to **Apps & Features**. Nothing else is needed on that computer except DaVinci Resolve.

- **GPU**: RTX 20-series or newer with a current NVIDIA driver renders with CUDA. Anything else (older NVIDIA cards, old drivers, AMD, Intel) is detected when Resolve loads the plugin, and MatteFlow renders on the CPU instead. `MATTEFLOW_CPU=1` forces the CPU path.
- **Matte browser**: needs the Microsoft Edge WebView2 Runtime (built into Windows 11, and on most Windows 10 PCs). The installer checks and offers the download page if it's missing.
- **Mattes**: each user's library is created in their own `Documents\MatteFlow\Mattes` the first time the browser opens. Until then, the plugin uses the starter pack inside the installed bundle. Uninstalling leaves the library alone.
- The installer isn't code-signed, so Windows SmartScreen shows **"Windows protected your PC"** the first time. Click **More info**, then **Run anyway**. Signing it needs a code-signing certificate.

## Using it

1. Drag **MatteFlow** onto a cut between two clips.
2. In the Inspector, click **Open Matte Browser**. Resolve waits while it's open.
3. Click a matte to preview it (Space plays, arrow keys move), then **Use** (or double-click, or Enter).
4. Fine-tune in the Inspector: **Softness**, **Invert Matte**, **Framing** (stretch, fill or fit, flips) and **Edge** (a coloured band leading the wipe).

The two kinds of matte:

- **Luma wipe**: one black and white image. Dark areas change first, white areas last; Softness sets how soft the edge is.
- **Animated matte**: a sequence of frames played across the transition. White shows the new clip. Mattes that run white to black are flipped automatically, and Invert plays the matte backwards.

You can also type a matte's name into the **Matte** field.

## Timing

- **Timing**: *Fit to Transition Length* (default) plays the matte over the whole transition, however long you drag it. *Resolve Transition Curve* follows Resolve's own Ease and curve settings instead.
- **Trim Holds** (animated mattes, on by default): many matte clips hold a still frame for a while at the start or end. MatteFlow skips those, so the part that moves fills the transition. Nothing in your library is changed.
- **Stop at Peak** (animated mattes, on by default): some mattes go to full and come back again (cover-and-reveal overlays), which would show clip B, swing back to clip A, then cut. MatteFlow detects them and plays only up to the peak, so the transition ends on clip B. The Inspector's status line says when it has done this.
- **Finish Cleanly** (animated mattes, on by default): if the part played doesn't start fully on clip A or end fully on clip B (for example a glitch flash that never covers the whole frame), the rest fades in over the first or last 15% of the transition instead of cutting.
- **Use From / Use To** (animated mattes): play only part of the matte, in % of the part MatteFlow would use. For mattes the automatic rules don't suit.
- **Frame Blending** (animated mattes, on by default): when the transition is longer than the matte, neighbouring matte frames are blended for smooth slow motion. Off: frames repeat.

A transition can only be as long as the spare frames ("handles") on both clips allow; Resolve limits the length otherwise.

Diagnostics: create an empty `%APPDATA%\MatteFlow\debug.txt` and MatteFlow writes what Resolve reports for each frame it renders to `debug.log` next to it. Delete the file to turn it off.

## Effects

Under the main controls, every transition has effects that work on any matte, still or animated. All are off until you raise their amount:

- **Stop Motion**: holds each step for 1 to 12 frames (2 = on twos), so the wipe, animated mattes and all the effects step like stop motion.
- **Grain**: breaks the edge between the clips into grain (size, and whether it changes every frame).
- **Turbulence**: tears the edge with rough fractal displacement; best on hard black and white mattes (size, detail, how fast it churns).
- **Heat Wave**: a smooth rising ripple on the matte edge. *Heat on Picture* (off by default) ripples the clips themselves too.
- **Glitch**: slices of the matte jump sideways. *Glitch on Picture* and *RGB Split* (both off by default) also glitch the clips in those slices.
- **Effects Seed**: a different random pattern.

By default every effect only changes the matte, so only the edge between the clips is affected. The optional effects on the clips fade in and out over the transition, so it still starts exactly on clip A and ends exactly on clip B. They run on CUDA and on the CPU alike.

In the matte browser, click the star on a matte (or press F) to make it a favorite: favorites are listed first, and *★ Favorites* shows only them. They're kept in the library's `.favorites.json`.

## Adding mattes

In the browser: **Add files**, **Add folder**, or drop things onto the window. It takes:

- images (PNG, JPG, TIFF, WebP, BMP, TGA), which become luma wipes and are levelled to use the full black-to-white range
- videos (MOV, MP4, MXF, WebM...), which become animated mattes. If the video has an alpha channel, the alpha is used.
- folders of numbered frames, which become one animated matte
- `.zip` packs (like Envato downloads), unpacked and imported in one go

From a command line, or when Claude is adding mattes for you:

```
MatteFlowBrowser.exe --import "C:\Downloads\ink-transitions.zip" --source "Envato: Ink Transitions" --tags ink,organic
```

The browser app lives at `C:\Program Files\Common Files\OFX\Plugins\MatteFlow.ofx.bundle\Contents\Win64\MatteFlowBrowser\`.

### Getting mattes from Envato through Claude

With the Envato connector on and this chat linked to your computer, ask something like "find me five ink-style luma matte transitions on Envato and add them to MatteFlow". Claude searches, shows you the options, downloads the ones you pick and runs the import above. Envato licences items per project, so say which project they're for.

## Library layout

```
Documents\MatteFlow\Mattes\
  Iris Open\matte.png            luma wipe (16-bit grey PNG)
  Iris Open\matte.json           name, tags, source
  Ink Bloom\frames\0001.png ...  animated matte
  Something.png                  a loose image works too
```

To keep the library somewhere else, use **Change** at the bottom of the browser (it writes the path to `%APPDATA%\MatteFlow\library.txt`), or set the `MATTEFLOW_LIBRARY` environment variable. Deleted mattes go to the library's `.trash` folder.

## How it's built

| File | What it does |
|---|---|
| `src/MatteFlowPlugin.cpp` | OFX transition: parameters, the browser button, picking the matte frame, CPU render |
| `src/MatteFlowCuda.cu` | CUDA kernel. Mattes live on the GPU as 16-bit textures (cached by file, so a still is uploaded once), hardware bilinear sampling, one thread per pixel, runs on Resolve's own CUDA stream |
| `src/MatteMath.h` | The blend maths, shared by the CUDA and CPU paths (the browser preview uses the same formula) |
| `src/MatteStore.cpp` | Finds mattes in the library, decodes them (stb_image) and keeps up to 1 GB of frames in memory |
| `src/BrowserLauncher.cpp` | Starts the browser, keeps Resolve's window disabled but responsive until it closes, reads the pick |
| `browser/matteflow_browser.py` | The browser window (pywebview, Edge WebView2) |
| `browser/matteflow_library.py` | Library scanning, previews and imports (ffmpeg for video) |
| `browser/ui/index.html` | The browser's interface |
| `tools/make_starter_mattes.py` | Regenerates the 17-matte starter pack in `mattes/` |
| `tests/` | Checks the library lookup and render maths (`tests/run_tests.sh` on Linux/macOS) |

To work on the browser's interface in a normal web browser: `py browser\matteflow_browser.py --serve 8765`, then open http://127.0.0.1:8765.

## Not done yet

- It hasn't been run inside Resolve yet. The plugin compiles with and without CUDA and the render maths are tested, but the first real run may need small fixes.
- No macOS (Metal) render path; on a Mac it would render on the CPU.
- Video mattes are converted to frames on import; the plugin doesn't read video files directly.
