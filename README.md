<p align="center"><a href="https://asciiverse.sh"><img src="https://asciiverse.sh/img/logo.png" alt="Asciiverse: where text comes alive" width="396"></a></p>

> Part of [Asciiverse](https://asciiverse.sh), a free collection of over 400 terminal games and programs, old and new, installed and launched by one small client, [av](https://asciiverse.sh/get-av.html). To run this one: `av install calm`

# CalM

Fly into a fractal. Not across a flat picture of one, as in its sister
[XaoS](https://github.com/theasciiverse/xaos-terminal), but in among it: the Mandelbulb hangs in the dark
like a planet of glowing coals, and as you drift down onto one of its
bulbs it turns out to be covered in smaller bulbs, and those in smaller
ones, for as long as you care to keep going. Slip through a window of the
Menger sponge and there are windows in its walls, and windows in theirs.
Inside the Mandelbox, halls of round lanterns open onto more halls. XaoS
is chaos in the plane; CalM is the same wonder, with depth, light and
quiet.

Its name is written like its sister's, a capital at each end, and the M
is for the three it was made for: the Mandelbulb, the Mandelbox and the
Menger sponge.

CalM draws in your terminal, in full colour, through Notcurses: in the
terminal's own pixels where it has Kitty or Sixel graphics, and in
coloured blocks, braille dots or plain characters where it does not.
Every picture is ray marched as you fly, lit by a low warm sun and a
cool fill light, with soft shadows, darkened crevices, haze and a glow
around the edges, and coloured through the same nine palettes as XaoS.
While you move it draws quick, rough frames; stop, and the picture
settles, finer each moment. It runs on Linux, macOS and Windows.

Its menus, dialogs, help viewer and palettes are XaoS's own, so the two
look and work alike: the menu bar on the top row, `t` to hide it, `h` for
help, `w` for the tour, `n` for the next renderer, `q` to quit.

## The fractals

- **Mandelbulb** (Daniel White and Paul Nylander, 2009): the Mandelbrot
  set's formula taken into three dimensions with spherical coordinates.
  `]` and `[` morph its power, and the bulbs multiply or melt.
- **Mandelbox** (Tom Lowe, 2010): space folded into a box and a ball,
  over and over. Coral-carved cubes at one scale, cities in a cube at
  another.
- **Menger sponge** (Karl Menger, 1926): a cube with tunnels through
  tunnels through tunnels.
- **Quaternion Julia**: Julia sets of Hamilton's four-dimensional numbers,
  seen in a 3D slice; `]` and `[` turn the constant and the shape flows.
- **Sierpinski tetrahedron**: a pyramid of four pyramids of four pyramids,
  as a kaleidoscopic IFS after Knighty.
- **Kaleidoscope**: a sponge folded through turning mirrors into frost,
  coral and labyrinths; `]` and `[` set the twist.

## Flying

- **Drag** with the left button to look round; drag with the right to
  slide. **Wheel**, **Up** and **Down** push you forward and back, and
  you glide on and slow down by yourself.
- **Ctrl** with a left drag turns the fractal in your hands: you orbit
  round the middle of what you see. **o** (View, Orbit) makes every left
  drag orbit.
- **f** switches on your torch for the deep caves, where the sun does
  not reach: a cone of light where you look, with shadows; a saved place
  remembers it.
- **Left** and **Right** turn (with Shift, slide); **Page Up** and
  **Page Down** rise and sink; **Home** and **End** look up and down;
  **Shift** with **W A S D** flies as in a game; **Space** stops.
- Speed follows your distance to the surface: far out you cross the whole
  fractal in a moment, close in you slow to a crawl and never quite touch
  it. **u** undoes each flight, fractal or palette change.
- **1** to **6**: the fractals. **]** and **[**: morph. **g**: the next
  palette, **+** and **-** shift it. **l**: where you are. **r**: draw
  again.

## Places and the tour

The Places menu holds twenty-one spots worth the trip, from The Heart of
the Bulb and The Long Tunnel to The Hall of Lanterns, Douady's Rabbit
inflated into a sculpture and the inside of the Sierpinski pyramid, each
in colours chosen for it. Choose one and CalM glides there round the
fractal, or fades across when the way is blocked. **w** starts the tour,
which visits them all in turn until you press a key, and leaves you
there to explore.

**s** saves where you are, under a name, to Places, Your places: a small
text file in `~/.local/share/calm/places` (`%APPDATA%\calm\places` on
Windows), in the manner of XaoS's position files:

```lisp
(fractal 'mandelbulb)
(power 8)
(camera 1.55 0.85 1.75)
(lookat 0 0 0)
(fov 55)
(namedpalette 'ember 0)
(text "The Heart of the Bulb")
```

File, Open place opens one from anywhere; File, Save image draws the view
as a PNG, as large and as smooth as you like.

## The command line

```sh
calm                          # the Mandelbulb
calm -tour                    # start with the tour
calm -place tunnel            # start at a place, by name or by file
calm -fractal mandelbox       # or in another fractal
calm -blitter sextant         # auto, pixel, octant, sextant, quadrant, half, braille, ascii
calm -render lanterns -size 1920x1080 -samples 16   # a PNG, no terminal needed
calm -places                  # the places
calm -bench                   # time the renderer
```

Inside tmux or GNU screen CalM keeps to character cells unless you ask
for pixels. Started from the folder it is installed in, as av starts it,
CalM saves pictures in your home folder instead, so nothing is lost when
it is uninstalled.

## Building

```sh
docker run --rm -v "$PWD":/src -w /src alpine:3.22 sh asciiverse/build.sh   # Linux, static
CC_ARCH=arm64 sh asciiverse/build.sh                                       # macOS
sh asciiverse/build.sh                                                     # Windows, in MSYS2 (UCRT64, CLANGARM64)
sh asciiverse/stage.sh                                                     # the archive, in stage/
```

The places (`places/*.cpl`) and the help (`help/calm.hlp`) are compiled
into the binary. How CalM is put together, what came from XaoS, how fast
it is and how a GPU could join in are in PATCHES.md.

## Credits

CalM is by Asciiverse. Its menus, dialogs, file picker and help viewer
are those of the Asciiverse XaoS's Notcurses driver, its help format and
markup (xshl) are XaoS's, and its palettes are XaoS's named palettes;
XaoS is by Jan Hubicka, Thomas Marsh and the XaoS contributors. Viridis
and Magma are matplotlib's colour maps, by Stefan van der Walt,
Nathaniel Smith and Eric Firing (CC0). Notcurses is by Nick Black and
its contributors, ncurses by Thomas E. Dickey and the Free Software
Foundation.

The rendering stands on the shoulders of the fractal art community:
sphere tracing (John C. Hart), Inigo Quilez's soft shadows and exact
Menger sponge distance, Knighty's kaleidoscopic IFS folds, Krzysztof
Narkowicz's fit of the ACES filmic curve and Martin Roberts' R2 sequence
for the anti-aliasing samples.

## Licence

GPL-3.0-or-later (COPYING). The parts from XaoS are GPL-2.0-or-later.
Linked with Notcurses, Apache-2.0, shipped as COPYING.notcurses,
libunistring, LGPL-3.0-or-later or GPL-2.0-or-later, zlib, under the
zlib licence, and ncurses, under its own MIT-style licence, shipped as
COPYING.ncurses.
