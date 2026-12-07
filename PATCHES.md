# How Calm is made

Calm is new code by Asciiverse, written in 2026 as the sister of the
Asciiverse [XaoS](https://github.com/theasciiverse/xaos-terminal), the
terminal-only continuation of XaoS 3.7. It is not a fork of anything:
there is no upstream. What it takes from XaoS, it takes so the two
look and work alike, and this file lists that, along with how the
renderer works, how fast it is, and how a GPU could be added.

## What comes from XaoS

From the Asciiverse XaoS, branch `asciiverse`, as of v3.7-av.13:

- `src/gui.c`: the menus, dialogs, file picker and help viewer of XaoS's
  Notcurses driver (`src/ui/ui-drv/nc/nc_gui.c`), the same look, keys and
  mouse handling. Changed: the menus come from Calm's own registry
  (`src/menu.c`) instead of XaoS's xmenu; the help text is compiled in;
  numbers in dialogs are plain doubles; links to `*.cpl` in the help fly
  to that place; the help's title says Calm, and `h` closes it as it
  opens it. The entry points are `ncgui_help`, `ncgui_dialog`,
  `ncgui_menu` and `ncgui_refresh` instead of XaoS's driver table.
  One addition: an Open dialog whose pattern names a folder
  (`folder/*.cpl`) opens the picker in that folder, on the first file.
- `src/xshl.c`, `src/xshl.h`: XaoS's hypertext markup for the help,
  unchanged but for includes.
- `src/help.c`: XaoS's `help_make`, reading from memory instead of a file.
- `src/menu.h`, `src/menu.c`: the shape of XaoS's `xmenu.h` (menus of
  items with keys, checkboxes, radio buttons and dialogs), cut down and
  written anew.
- `src/tui.c`: the terminal side follows XaoS's Notcurses driver
  (`ui_nc.c`): the planes (picture, text, menus), the table of blitters
  and View, Renderer with Next renderer on `n`, best-blitter detection
  (pixels outside tmux and screen, then octants, sextants, quadrants, half
  blocks), the darkened backdrop behind text, and the message and title
  lines. Flying, the passes and the tour are Calm's own.
- `src/palette.c`: XaoS's nine named palettes (Ember, Ice, Nebula,
  Ocean, Gold, Forest, Sunset, Magma, Viridis) and their Catmull-Rom
  interpolation, so the sisters share their colours. `g` steps through
  them in both.
- `help/calm.hlp`: XaoS's help format (`%page`, xshl markup).
- Place files (`*.cpl`) are s-expressions in the manner of XaoS's
  position files: `(fractal 'mandelbulb)`, `(namedpalette 'ember 0)`,
  `(text "...")`.
- `asciiverse/build.sh`, `asciiverse/stage.sh`, `asciiverse/nfpm.yaml`,
  `.github/workflows/release.yml` and `asciiverse/ci/windows-smoke.sh`:
  XaoS's recipe. Notcurses 3.0.18 (`9a508f4`) with the same three patches
  (`asciiverse/patches/`: Ghostty's bottom row, tmux replies, and the
  mouse outside the window, whose negative pixel positions fell apart into
  key presses; XaoS's PATCHES.md tells each), ncurses
  6.5, libunistring 1.3 and zlib 1.3.2, static musl on Linux, both
  architectures on macOS, MSYS2 on Windows.

Keys follow XaoS where both have the action: the menu bar (`Esc`, `F10`,
`t`), `h` help, `l` coordinates, `w` tour, `s` save, `u` undo, `n` next
renderer, `g` palette, `[` and `]` for the parameter (XaoS's power keys),
`1` to `6` for the fractals, `q` quit. Because `w` and `s` are XaoS's
tour and save, game-style flying is on Shift with W, A, S and D.
Orbiting, which XaoS has no need of, is Ctrl with a left drag, or `o`
(View, Orbit) for every left drag: XaoS's `o` is Rotation, the nearest
thing it has.

## The renderer

Each fractal is a distance estimate (`src/fractals.c`): from any point,
a distance the surface is at least as far as. `shade_pixel ()`
(`src/render.c`) is the whole per-pixel kernel and the only one: it
marches a ray along the estimate (sphere tracing, inside a bounding
sphere, with the hit threshold growing with distance so detail matches
the pixel size), finds the normal from four more estimates, and shades:

- a warm key light over the left shoulder and a cool fill from the
  right, both fixed to the camera so the view is always lit; a sky term
  and a rim;
- soft shadows towards the key light (Inigo Quilez's penumbra method)
  and ambient occlusion from five short steps along the normal;
- colour from the orbit trap through the palette, mixed with a more
  saturated version of it, and a glow from the steps that passed close
  to the surface, in the palette's brightest colour;
- fog into the palette's darkest colour, then Narkowicz's ACES curve
  and gamma.

Anti-aliasing adds samples jittered by Martin Roberts' R2 sequence into a
float buffer. The worker pool (`render.c`) is pthreads on every core,
taking rows in turn; the main thread only reads the terminal and draws,
and can drop a job when the view moves on.

The explorer draws in passes (`src/tui.c`):

1. **Moving**: while you fly or the tour glides, frames at a reduced
   resolution chosen from the last frame's time to keep about 38 ms a
   frame, without shadows or occlusion. When full-resolution frames are
   cheap enough (under 10 ms), moving frames get the full lighting too.
2. **Preview**: as soon as you stop, one full-resolution frame, cheap.
3. **Still**: full lighting, then sample after sample, 6 in pixel mode and
   10 in blocks, each one shown as it lands.

## Speed

Measured with `calm -bench` (one moving frame averaged over three, and
one still sample) on an AMD Ryzen 9 5900X, 24 threads, Linux, the static
musl build, on 2026-12-07 while other work kept the machine at a load of
9 to 13, so these are on the slow side. 200x174 pixels is what a 200x87
cell terminal shows in half blocks; 1280x720 is the pixel mode's size.

| View | 200x174 moving | 200x174 still | 1280x720 moving | 1280x720 still |
|---|---:|---:|---:|---:|
| Mandelbulb, home | 3.6 ms | 5.6 ms | 79.3 ms | 143.7 ms |
| Mandelbox, home | 2.6 ms | 5.0 ms | 49.0 ms | 84.6 ms |
| Menger sponge, home | 1.2 ms | 2.0 ms | 20.8 ms | 32.7 ms |
| Quaternion Julia, home | 1.3 ms | 1.7 ms | 26.4 ms | 39.4 ms |
| Sierpinski tetrahedron, home | 1.5 ms | 1.8 ms | 26.4 ms | 30.9 ms |
| Kaleidoscope, home | 1.9 ms | 3.1 ms | 34.4 ms | 54.4 ms |
| The Heart of the Bulb | 3.3 ms | 6.3 ms | 81.6 ms | 145.5 ms |
| The North Pole | 4.8 ms | 10.8 ms | 180.2 ms | 346.9 ms |
| The Bulb Reef (slowest) | 8.3 ms | 18.2 ms | 344.0 ms | 681.8 ms |
| The Hall of Lanterns | 6.9 ms | 11.6 ms | 196.5 ms | 335.7 ms |
| Box City | 6.1 ms | 17.7 ms | 219.6 ms | 443.7 ms |
| The Long Tunnel | 2.8 ms | 5.2 ms | 67.6 ms | 169.0 ms |
| The Labyrinth | 3.1 ms | 6.6 ms | 93.6 ms | 200.1 ms |

In blocks every view flies at full resolution, most with full lighting.
In pixel mode at 1280x720, moving frames drop to a lower resolution to
hold the frame rate (the Bulb Reef flies at roughly a third of the width),
and a still picture of 6 samples takes from about 0.15 s (The
Pyramid) to about 4 s (the Bulb Reef). `calm -bench -size WxH` measures
any size; every place is in the list.

## A GPU path

Not in v0.1, on purpose: the CPU path had to come first, and it is the
reference any GPU version would be tested against. What one would take:

- **The kernel is ready to port.** `shade_pixel ()` and the distance
  estimates it calls are plain float arithmetic on a small per-frame
  struct (`struct frame`: camera, lights, palette lookup table, fractal
  parameters). As a compute shader (WGSL or GLSL) each invocation is one
  pixel and one sample; the accumulation buffer and the R2 jitter carry
  over as they are. The palette is a 512-entry table, a small buffer or a
  1D texture.
- **The static build can't load a GPU driver.** Linux releases are fully
  static musl binaries, and musl's `dlopen` does not work in a static
  binary, so it cannot load `libvulkan` or a Vulkan driver at run time.
  A GPU build would be a second, dynamically linked variant (glibc on
  Linux, the system libraries on macOS and Windows), offered beside the
  static one, with the static build as the fallback that always runs.
- **The fallback chain** would follow the house rule: a discrete GPU, then
  an integrated one, then a software GPU (Mesa's lavapipe on Linux, WARP
  on Windows), and only then the CPU kernel. A software adapter compiles
  the shader to SIMD across all cores with LLVM, so even without a GPU it
  may beat this C kernel; that has to be measured on Calm's kernel, not
  assumed.
- **Testing without a GPU**: with lavapipe, pinned through
  `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json`, the GPU path
  can be checked against the CPU renderer image by image in CI.

None of this is built yet, and there are no GPU numbers to report.

## Fixed while testing

- A frame that took longer than one turn of the main loop (4 ms) was
  started over at every turn until one happened to finish, so after a
  resize or a renderer change a slow first frame (any pixel-mode frame)
  could keep the screen black. A job is now dropped only when the view,
  the screen or the settings actually change.
- The render threads block all signals: the worker threads are made
  before Notcurses starts, and a SIGWINCH delivered to one of them never
  woke Notcurses' input thread, so a resize went unseen.
