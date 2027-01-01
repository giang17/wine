# D2D1 and DirectWrite

Part of [PATCHES.md](../../PATCHES.md): the changes of this branch to these parts of Wine, one entry
each. *Above* and *below* refer to this file.

- **D2D1 rendering**: the geometry pipeline that started as `d2d1-v6` — path geometry
  arcs, iterative constrained Delaunay triangulation with cycle detection, miter limits,
  shader-based antialiasing for fills, outlines and text, correct stroke joins,
  premultiplied gradient stops — plus PushLayer stencil clipping, an ImageBrush UV fix,
  scratch-buffer reuse and a constant-buffer dirty check on the hot path, and a private
  heap that keeps high-frequency geometry allocations out of the process heap. Cubic
  Bézier segments are subdivided before they are approximated, so an S-shaped curve — a
  filter response, an envelope, an EQ display — keeps its inflection instead of
  collapsing into a plain arc, and `GetBounds()` bounds the same chain. Consecutive
  `DrawLine()` calls with a solid brush are batched into one upload and one draw per
  colour (Serum 2's 3D wavetable view draws 68 352 lines that way: 2D→3D toggle 1 060 ms
  → about 80 ms). Consecutive solid-colour fills — `FillRectangle()`,
  `FillRoundedRectangle()`, `FillEllipse()`, `FillGeometry()` — are batched the same way:
  the antialiased fill meshes and the curve triangles of all of them go up in one vertex
  buffer each and are drawn per colour run, instead of two uploads and two draws with a
  full state setup per geometry, and `FillRoundedRectangle()` reuses one retained geometry
  per device context (fill only, no outline tessellation) instead of building a factory
  object per call. Cymatics Hotline draws its LCD dot matrix as 1 931 rounded rectangles
  per frame: 13.9 → 25.1 fps on a 2-core laptop, `wined3d_cs` 57 % → 12 %, the main
  thread at 65 % for nearly twice the frames, pixels identical except for 8-bit rounding
  where fills of one colour overlap. Closing a path geometry tests the control triangles of
  its Bézier pieces pairwise for overlap; pairs whose bounding boxes lie apart skip the test
  (half of `Close()` for glyph outlines, where it never split anything), and the result of
  `Close()` is kept by the figure data and copied back for an identical path
  (`WINE_D2D_FILL_CACHE=0` disables it): JUCE 8 draws text as path outlines rebuilt every
  frame — Hotline closes 27 glyph paths per frame, 37 distinct ones in all — so a frame's
  `Close()` time goes from 8.4 ms to 0.2–0.4 ms and the main thread from 62 % to 46 %,
  pixels identical. Bitmap brushes honour WRAP and MIRROR instead of degrading to CLAMP,
  so a tiled background is tiled rather than one tile with its edge texels stretched
  (SynthEdit panels). `SetTarget(NULL)` drops the render target bindings, so a swapchain
  back buffer is not held across `ResizeBuffers()`. The scratch vertex and index buffers are dynamic and written through a
  `WRITE_DISCARD` map instead of `UpdateSubresource()` — wined3d cannot rename a
  DEFAULT buffer from the client thread and drained the command stream once per
  primitive (1 090–1 940 synchronisations per 20 px resize step of the SynthEdit canvas,
  212 now) — and the private device context state is swapped in once per
  `BeginDraw()`/`EndDraw()` span rather than around every primitive (3 485 swaps per
  step, each a full state emission both ways, 28 now); a nested `BeginDraw()` on
  another context of the same device takes the state over and hands it back. The geometry
  of a layer mask goes through the same scratch buffers, and the index and vertex buffer of
  the quad `Clear()` draws are created once per device instead of once per device context:
  JUCE 8 creates about 3 400 device contexts while the preset list of Minimal Audio Current
  is scrolled for 4.6 s, and the two buffers of each cost two drains of the command stream
  (11 806 synchronisations in such a drag before, 4 399 now). `FillOpacityMask()` is
  implemented: the mask becomes the opacity brush of a rectangle fill, sampled from the
  source rectangle with linear filtering and clamped half a texel inside it, so a mask
  cut from an atlas does not bleed its neighbours — vatSys pre-renders every map label
  and symbol into 4096×4096 atlases and composites them this way, and the radar map had no
  text and no waypoint symbols at all while the method was a stub.
- **D2D1 curve edges**: a filled curve is drawn as a polygon plus one triangle per curve
  piece, and the antialiasing ramp of that triangle reaches half a pixel to either side of
  the curve. Next to a short piece the triangle is thinner than that, so both halves of the
  ramp were cut off. Cubic Béziers are split in geometry units, which means artwork defined
  in large units and scaled down — an SVG logo, an icon set — is all short pieces, and its
  round edges came out stepped. Curve triangles now get a skirt on their open side, and
  the polygon ramps towards a curve seam by the distance to the curve instead of staying
  opaque up to it (including triangles that touch the outline only at a corner). Measured
  against box-filter coverage on a ring of radius 15 px drawn the way an SVG is, RMS error
  at the outer edge 0.061 before, 0.012 after, Windows 10 0.031; the d2d1 tests fail at
  the same places as before. Visible on the Steinberg logo of HALion 7's Writing Room Synths
  macro page
- **D2D1 shared bitmaps from `IDXGISurface2`**: `CreateSharedBitmap()` accepted a DXGI surface only
  as `IDXGISurface` or `IDXGISurface1` and returned `E_INVALIDARG` for `IDXGISurface2`. Pro Tools
  2026.11 creates the bitmap of its windows that way, then drew the NULL bitmap in `WM_PAINT`
  (which faults on Windows as well) and showed black windows. Windows 10 22H2 returns a bitmap
  for all three surface interfaces and `E_INVALIDARG` for `IDXGIResource`; so does the fork now
  (issue 704). A bitmap shared with bitmap properties took its options from the surface only
  for the first two interfaces; shared as `IDXGISurface2` it was `TARGET | CANNOT_DRAW`, and
  `DrawBitmap()` of it left the target unchanged. Pro Tools draws its splash screen into a
  texture of its own and brings it into the back buffer that way: the splash stayed black.
  On Windows 10 22H2 a bitmap shared from a render-target texture has the options `TARGET`
  for all three interfaces and draws; so it does in the fork now (issue 705)
- **D2D1 straight edges stored as curves**: SVG exports often store a straight edge as a
  cubic Bézier with both control points on the chord. Filled, such a piece became a curve
  triangle of next to no area, and the skirt that carries its antialiasing ramp past the curve
  extrapolated the triangle's texture coordinates 0.75 px further: the ramp came out wide and
  uneven, and the edge looked stepped. Where the control point lay exactly on the chord and
  counted as inside the filled area, it was inserted into the outline, the triangulation made
  a triangle of zero area there, and that side lost its antialiasing. A piece whose control
  point lies within 1e-4 of the chord's length of the chord is filled along the chord now, and
  one within 1/16 px of it on the render target is drawn as a straight boundary edge, the
  threshold the stroke shader uses. RMS error against box-filter coverage: the Minimal Audio
  logo in Current's update popup (24 cubics, 12 of them straight edges) 0.304 → 0.048,
  Windows 10 0.046; a square of cubics with control points on its edges 0.251 and 0.100 →
  0.017, Windows 0.034. Curve fills change by at most 4/255 on 5 pixels of 158 400, and the
  d2d1 tests fail at the same places as before
- **D2D1 stroked curves**: `DrawGeometry()` and `DrawEllipse()` draw a curve's stroke as a
  strip of triangles that ended exactly at the stroke edge, so the half of the antialiasing
  ramp outside the edge had no pixels to run on and a stroked circle lost 3 % of its area;
  the strip now carries the same 0.75 px skirt the straight outline already had. The arc
  shader's distance estimate is corrected for curvature (it was 6 % short on a 3.4 px stroke
  around a 13 px radius, bright outside and dark inside), and a Bézier piece is drawn as its
  chord only when its control point lies within 1/16 px of it instead of a whole pixel — a
  path in large units, split into 30° pieces, had every piece replaced by a chord half a pixel
  inside the curve and its stroke moved inwards by a fifth of a pixel. RMS error against
  box-filter coverage on the stroked ring of issue 444: 0.067 → 0.011 (Windows 10 0.032),
  scaled stroke 0.169 → 0.011; fills and the d2d1 tests unchanged. A cubic is split into at
  least one quadratic per 45° of turn, whatever its units: a single quadratic through a quarter
  circle lies up to 1.1 % of the radius inside it, and a ring drawn under an up-scaling
  transform (where the unit-based tolerance allowed one piece) had its stroke a twentieth of a
  pixel inside the ideal ring; the Bézier stroke distance is exact to second order now, which
  takes the width error off wide strokes (6 px: 0.019 → 0.014)
- **D2D1 path closing**: `ID2D1GeometrySink::Close()` splits Bézier pieces where they cross
  another piece of the path. The search subdivides both pieces down to 1/1024 of their range
  and took every final pair whose bounding boxes still overlapped as a crossing, so two curves
  running along each other were split all along the stretch they share. The round caps of
  strokes that meet at one point lie on the same circle: the download arrow in Minimal Audio
  Current's preset list (three strokes, 1 DIP wide) grew from 24 pieces to 2159, the pairwise
  passes after the search took 70 ms per close, and the icon is rebuilt on every repaint, so
  the list fell behind while its scrollbar was dragged. A crossing is reported only where the
  chords of the final pieces cross now: 1.7 ms for that path, and the busiest thread of Reaper
  spends 207–221 instead of 379–417 ticks on the same drag. Rendering is pixel-identical at
  1x and 2x, and the d2d1 tests fail at the same places
- **D2D1 stroke styles**: `DrawGeometry()` and `DrawLine()` took only the miter limit and the
  transform type from a stroke style; every join was mitered and every end flat, whatever the
  style asked for, and the mitered join fan was all but invisible under antialiasing, leaving
  only its spike. Serum 2 strokes its waveforms with round joins and round caps, and the spikes
  showed as thin dark hairs at every peak once the view was zoomed in. Joins now follow
  `lineJoin` — miter clipped at the limit, bevel, miter-or-bevel, round — and open figures
  and lines get their `startCap`/`endCap` (flat, square, round, triangle). The corner's four
  vertices are built by the outline vertex shader from the two directions and the join type,
  and the pixel shader ramps the exact outline (a disc for round, three bounding lines for the
  rest) instead of relying on the geometry. On the zig-zag of `projects/d2d1-curve-edge-aa`
  the round-joined stroke went from RMS 0.098 to 0.007 against the ideal coverage (Windows 10
  0.015), miter and bevel to 0.021 and 0.024 against Windows; 28 stroke figure checks in the
  d2d1 suite pass that did not before (56 → 28 failures). Dashed strokes (`dashStyle`,
  `dashOffset`, `dashCap`, custom dash arrays) were drawn solid; the figures are now cut into
  dashes along their arc length and the pieces drawn with the joins they cross, following
  Windows 10 as measured in 42 cells of `projects/d2d1-dash-449` (workspace): dash ends at the
  start or end of an open figure take `startCap`/`endCap`, all others `dashCap`; dashes of
  length zero are only their caps; the start point of a closed figure ends the dashes there
  with dash caps unless one dash runs all around; the pattern is measured in geometry space
  for a normal stroke and on the device for fixed and hairline ones. A hairline stroke is one
  pixel wide now (it was drawn with the transformed width). Every cell is within RMS 0.023 of
  Windows (before: all solid); solid strokes render pixel-identical, the d2d1 tests fail at the
  same places (issue 449). The flat end of a stroke — the start or end cap of an open figure,
  or a flat dash cap — was cut hard by the rasterizer: a flat cap draws nothing, and the quad of
  a straight segment or the strip of a curve piece ended on the line across the end, so on a
  diagonal the end stepped where Windows ramps it (the 45° zig-zag of the dash cells: 255 and 0
  at the figure's start and end against Windows' 143). A piece that ends in a flat cap now runs
  0.75 px past the end, and the pixel shader ramps the end like the sides, a corner pixel with
  the product of both ramps (Windows 48, the fork 97 before and 48 now). The zig-zag cells go
  from RMS 0.014 to 0.008 against Windows, the dashed cubic from 0.023 to 0.013, the rotated
  dashed line from 0.023 to 0.005, the bevel and miter zig-zags of `d2d1-curve-edge-aa` from
  0.024 and 0.021 to 0.018 and 0.013; round, square and triangle caps, joins, closed figures and
  fills render pixel-identical, the d2d1 tests fail at the same places. What remains at the
  ends is Windows' own coverage (0.56 on a 45° end line through the pixel centre, where the
  area is 0.50). Round caps are not touched: Windows draws them as polygons — a dot of radius 2
  covers 11.3 px² like an inscribed octagon, radius 3 covers 27.4 of 28.3 — and the fork draws
  the disc, which is why round dots and dash ends come out 3–10 % brighter than on Windows
  (issue 571)
- **D2D1 mesh indices**: the fill and stroke meshes indexed their vertices with 16 bits
  (`struct d2d_face`, `DXGI_FORMAT_R16_UINT`; upstream the same), so a mesh of more than 65,536
  vertices wrapped its indices and drew triangles between the wrong points. The stroke outline has
  four vertices per segment and per join, so every stroke of a figure of 16,384 segments or more
  was affected: a 3 px stroke of a closed figure of 64,000 vertices showed half of its baseline or
  half of its wave (2,052 and 3,137 lit pixels, the figure with 4,000 or 16,000 vertices 10,702 and
  10,652); a fill of 800,000 vertices tessellated whole and shifted so that the vertices in view
  had indices around 400,000 drew nothing. The fill lost faces as well, not only their places: the
  face of a wrapped index points at a wrong vertex, its orientation test fails about half the time
  and the face is dropped -- the whole tessellation of a 400,000-point wave produced 202,880 faces
  for 399,318 vertices and produces 399,431 now (2,000,000 points: 1,008,740 and 2,010,498), so
  Close() and the fill of such a path take correspondingly longer (1.97 s instead of 1.23 s, 585
  instead of 283 ms), the time per face being unchanged. The indices, the index buffers and the
  edge keys of the fill antialiasing are 32 bits now: the 64,000-vertex stroke is complete (10,635 pixels, the
  two orders of the figure pixel-identical), the shifted fill shows its wave (87,176 pixels, the
  clipped tessellation of issue 572 draws 87,177), the whole and the clipped tessellation of the
  fill in view differ in 32 pixels where the wrapped indices had made 1,029. Every image of
  `d2d1-dash-449` and `d2d1-curve-edge-aa` is pixel-identical, the d2d1 tests fail at the same
  30 places (issue 575)
- **D2D1 antialiasing ramp**: the shape pixel shader turned the signed pixel distance from a
  pixel centre to an edge into coverage with `saturate(d + 0.5)`, which is the covered area only
  for an edge parallel to a pixel side. Across a 45° edge the pixel's corners reach 1/√2 from its
  centre, the area is quadratic near both ends of the ramp and below the line on both sides of
  the edge: a 45° stroke of width 4 covered 5.76 instead of 5.66 per pixel row (0.38 and 1.00 at
  0.12 px outside and 0.59 px inside the edge, where the area is 0.34 and 0.985 and Windows 10
  draws 0.33 and 0.98). The coverage is now the area of the pixel inside the edge, from the
  distance and the edge normal in pixel space (`edge_coverage()` in the shape pixel shader): the
  screen derivatives of the across coordinate or of a line distance for straight segments and
  for miter, bevel and square pieces, the offset from the centre for round joins and caps, the
  gradient of the implicit form for curves, the gradients of the edge weights for fill edges;
  the line across a flat end crosses the pixel grid at the side's angle and takes the side's
  normal. Edges on the pixel grid render pixel-identical. The 45° zig-zag dash cells go from
  RMS 0.008 to 0.005 against Windows with coverage sums within 0.7 of Windows (before +13 of
  774); against the ideal box-filter coverage of `d2d1-curve-edge-aa` all 22 rings, discs and
  strokes improve (rotated square 0.013 → 0.003, DrawEllipse stroke 0.012 → 0.003, hairline
  ring of radius 40 0.017 → 0.005, round joins 0.007 → 0.004). Cells with round caps end up
  0.001 further from Windows, which draws polygons there (issue 571); the d2d1 tests fail at the
  same 30 places (issue 573)
- **D2D1 geometry realizations**: `DrawGeometryRealization()` drew only into a command list;
  on a bitmap, DXGI surface or swap chain target it returned without drawing, so an application
  that uses `CreateFilledGeometryRealization()` / `CreateStrokedGeometryRealization()` lost the
  shape entirely. Upstream has the same stub. A realization keeps the geometry it was created
  from, and it is now drawn like `FillGeometry()` / `DrawGeometry()` on every target, with its
  stroke width and stroke style; the flattening tolerance given at creation is not applied.
  `test_geometry_realization()` checks the pixels now (6 failures before, 0 after). No affected
  application is known — JUCE 8.0.0 to 8.0.15 never call the API
- **D2D1 layers on an opaque target**: a layer bitmap inherited the target's alpha mode,
  so on a render target created as `ALPHA_MODE_IGNORE` the layer's own coverage was thrown
  away and everything drawn inside it turned the background colour, usually black. All
  three `PopLayer()` paths now composite the layer as premultiplied. Visible as rectangular
  black areas swallowing clip contents and volume curves in Fender Studio Pro 8
- **D2D1 effects and colour**: Color Management effect (registration plus the
  scRGB → sRGB transfer function applied in the shape pixel shader),
  ID2D1GradientStopCollection1, sRGB pixel formats for WIC-sourced bitmaps — required by
  GMPI/SynthEdit plugins, which render linearly in 16-bit float and composite their GUI
  through the Color Management effect. `CLSID_D2D1GaussianBlur` was registered, so
  `CreateEffect()` succeeded, but `DrawImage()` had no case for it and drew nothing — JUCE's
  `GlowEffect` rendered empty under Direct2D; the blur is now evaluated over three standard
  deviations, for A8 and 8-bpc BGRA/RGBA
- **D2D1 device creation**: every device compiled the shape and effect shaders from HLSL
  source, 27 ms each time, and every WIC, DC and HWND render target creates a device of its
  own. The compiled code is kept in the factory now and shared by its devices. Nuendo 15
  draws the icons of its "Add Track" submenu into one WIC render target after another
  (38 for 19 icons); opening the submenu took 1.42 s, during which the menu ignored the
  mouse, and takes 0.22 s now
- **D2D1 device context options**: `CreateDeviceContext()` printed a `FIXME` for
  `D2D1_DEVICE_CONTEXT_OPTIONS_ENABLE_MULTITHREADED_OPTIMIZATIONS`, the option JUCE's
  Direct2D backend passes for the device context it creates per paint. The option is a
  hint, and this implementation does not spread rendering across threads, so there is
  nothing for it to switch on: it is accepted silently now, and the `FIXME` is left for
  bits the enumeration does not define. Cymatics Hotline with its editor open, 25 s with
  `+fixme`: 661 of 815 log lines were that message, 0 of 154 now. Under `+d2d` the
  contexts remain visible as one `Created device context` line per call (561 in 10 s)
- **D2D1 multi-threaded factories**: a device context of a `D2D1_FACTORY_TYPE_MULTI_THREADED`
  factory holds the factory lock for the whole of every call, as Windows serialises the
  calls on the objects such a factory creates. The lock used to cover only the D3D11
  submission; the constant buffer maps, the scratch buffers and the line and fill batches
  ran unprotected, and two threads drawing onto one render target corrupted them. vatSys
  draws the runways of its map with `Parallel.ForEach` onto one bitmap render target and
  crashed in `ID3D11DeviceContext::Map()`, with DXVK and with wined3d. Eight threads
  calling `DrawLine()`/`DrawGeometry()` on one bitmap render target crashed every run in
  both architectures (wined3d assertion in 32-bit, heap corruption in 64-bit) and complete
  8 of 8 runs now; vanilla Wine 11.0 crashed 3 of 3 32-bit runs. JUCE 8 creates its
  factory multi-threaded as well. Single-threaded factories are unchanged
- **DWrite**: `DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC` is accepted instead of rejected,
  IDWriteFontSet::GetMatchingFonts is implemented, and the font fallback maps
  Miscellaneous Symbols and Arrows (U+2B00-2BFF), which fixes the star ratings in Serum 2,
  and Geometric Shapes (U+25A0-25FF), which fixes the password mask of Fender Studio Pro's
  login dialog (U+25CF drawn with a private font that lacks it). Miscellaneous Symbols
  (U+2600-26FF) is mapped as upstream (backport of a536be64a84 and d7b1a680a04 from Wine
  11.10 and 11.12): the music signs U+266D-266F went to no font before and go to Noto Sans
  Symbols now, the rest of the range to Noto Sans Symbols2 (`MapCharacters()` of the system
  fallback, 64 and 32 bit). This helps text laid out through DirectWrite; FL Studio
  2026 draws its chord names with its own font code and needs `malgun.ttf` instead (see
  `wine-font-setup.sh --segoe-from`).
  The per-fontface glyph cache used to die with the fontface, and text layout creates one
  per run: 17 208 fontfaces and 111 598 re-rasterisations of 196 distinct glyphs during a
  25 s SynthEdit resize. The cache now outlives the fontface, keyed by font file and face
  index.
  For a family that is not installed, JUCE 8 asks GDI for its substitute
  (`CreateFontFaceFromHdc()`) and maps that face back with `GetFontFromFontFace()`. DWrite
  referenced the file by win32u's NT path (`\??\Z:\...`), while the system collection holds
  the DOS path from the `Fonts` key, so the lookup always failed with `DWRITE_E_NOFONT` —
  even for Wine's own Tahoma. Cymatics Hotline (JUCE 8.0.4, asks for Helvetica Neue, which it
  does not embed) drew no button labels and retried about 19 times per second, each retry
  walking the whole collection; with ~3750 host fonts in the prefix its editor froze and the
  host stopped answering `Ctrl+Q`. The NT prefix is now stripped: Hotline asks twice, finds
  GDI's choice (Arial) and shows its labels. A prefix whose fonts directory holds the same
  file under two spellings (`arial.ttf` from the font setup next to an older `Arial.ttf`)
  still failed: GDI had loaded one, the `Fonts` key names the other, and local file
  references compare by write time and path. `GetFontFromFontFace()` now falls back to
  matching local files by path alone, ignoring case and write time, as Windows treats the
  two names as one file.
- **dwrite**: several threads can create fontfaces and register font loaders on one factory. The lists of
  loaders had no lock, a fontface was in the cache before it could be used, its cache list could be freed
  meanwhile, and FreeType faces were created and destroyed without the lock FreeType asks for. With
  `projects/dwrite-loader-threads-811` (four threads) each of 12 runs crashed or stopped, most within 15000
  rounds, also when the threads only created fontfaces of the same file; now 18 runs of up to 40 million rounds
  have no failed call, x86_64 and i386. The factory has one list of live fontfaces instead of one per loader, so
  `CreateFontFace()` works for a file whose loader was unregistered or belongs to another factory, as on Windows
  10 (`E_INVALIDARG` before). WineHQ bug 61059 reports the crash for Faithlife Proclaim, which loads fonts
  through SkiaSharp on several threads (not checked here). `dwrite_test font`: 0 failures, with a new test that
  passes on Windows 10 and crashed the old version in 3 of 3 runs (issue 811)
- **dwrite**: aliased and greyscale text of the same font and size no longer share their glyph bitmaps. The cache
  key did not tell them apart although an aliased bitmap has 1 bit per pixel: whichever came second was drawn from
  the bitmap of the first, squashed or garbled, and the larger greyscale bitmap was copied past the end of the
  buffer of the aliased one. `projects/dwrite-glyph-cache-mode-810` draws 25 pairs of modes at six sizes, with one
  font face and with a second one of the same file, and compares each texture with that of a new process: 0 of 300
  wrong for Arial and Tahoma, as on Windows 10; before, the program had 11 wrong pairs with Arial and then
  crashed at size 16. ClearType text was kept apart already. No affected application is known. `dwrite_test font`
  and `analyzer`: 0 failures, `layout` 1 as before (issue 810, WineHQ bug 60985)
- **dwrite**: scaled, rotated and mirrored text comes from the glyph cache. Any transform but the identity went past
  it, and Direct2D passes the scale of the DPI as a transform, so on a target above 96 dpi all text drawn from
  glyph bitmaps was rasterised again on every frame. A page of text on a 144 dpi target (Arial, 13 DIP, llvmpipe)
  took 215 ms per frame and takes 5.5 ms now (5.0 ms at 96 dpi); with Tahoma, whose hinting is cheaper, 16.4 ms
  and 4.7 ms. The cache has a limit that works: bitmaps were not counted, so 987 glyphs in 40 sizes left 92 MB in
  the process, 35 MB now. The limit is 8 MiB per font face, 4 MiB in 32-bit processes, because text that does not
  fit rasterises its glyphs on every frame, at 5 to 130 µs each depending on the font: 2000 ClearType glyphs in
  five sizes fit into 8 MiB, not into 4. Up to that size plain text takes the same time as before. An animated
  scale fills the cache with steps that may never return; the heap of the process then keeps up to about 90 MB (59 MB
  in 32-bit processes), measured with 3000 steps from 18 to 72 px. The pictures are the same as before in 1683
  cases per font (Tahoma, Arial, Noto Sans; ClearType, greyscale and aliased, bold and oblique, 17 matrices), 64
  and 32 bit. `WINE_DWRITE_GLYPH_CACHE` sets the limit in KiB, `0` turns the cache off. Measured with
  `projects/glyph-cache-836` (issue 836, 782acfcc1dc)
- **dwrite**: every font GDI offers is a font of the DirectWrite system collection. The
  collection is built from the `Fonts` key, and two kinds of GDI fonts were missing there.
  win32u writes one value per host font, named after the full name of the face; faces of
  different families that share a full name replaced each other, and only the file of the last
  one was in the key. Here Roboto is among the host fonts twice, as the family Roboto in
  `~/.local/share/fonts` and with the same full names in families named RobotoRegular,
  RobotoBlack and so on in `/usr/share/fonts/truetype/roboto-fontface`: of the 512 faces GDI
  enumerates in a prefix without fonts of its own, 12 were not found by
  `GetFontFromFontFace()`, all Roboto from `~/.local/share/fonts`, and a DirectWrite request
  for Roboto at weight 400 returned Roboto Medium, one at weight 700 Roboto Black. win32u now
  gives the face that holds the full name the plain value and writes the others as
  `Full Name [2] (TrueType)` and so on; all 512 are found. The second kind are files that lie in `C:\windows\Fonts` without
  a value in the key: win32u loads every file of that directory and keeps it when the host has
  the same font, so GDI used a file the collection did not hold. The system font set now also
  takes the files of the `Fonts` directory. In a prefix with 190 files there, 8 of them
  without a value (Bitstream Vera, Roboto), 9 of 737 faces were not found, now none; a font
  copied into the directory is a DirectWrite font without a registry entry. JUCE 8 maps the
  face GDI picked back with `GetFontFromFontFace()` and draws no text without a result.
  `dwrite:font` runs 469382 tests with 0 failures before and after. With it comes the backport
  of 5ba6d4690c9 from Wine 11.4 (Dmitry Timoshkov): a value of the `Fonts` key that an
  installer wrote for a font in the prefix is no longer deleted when the host has a font of
  the same name. Wine 12.0-rc2 has the same code in both places. Workspace
  `projects/dwrite-font-from-face-754` (issue 754)
- **dwrite**: the text reader behind `MapCharacters()` and the analyzers asks the source for
  more text only when a chunk is used up, or when it ends with a high surrogate and the range
  goes on. It used to ask at the last unit of every chunk; a source that serves its text only
  at position 0 then answered with no text and the reader returned U+0000 for the last
  character. JUCE 8 takes its fallback font from `MapCharacters()` with such a source. On
  "AB" `MapCharacters()` mapped 1 unit instead of 2, `AnalyzeScript()` added a run for the
  U+0000, `AnalyzeBidi()` gave the last Hebrew letter level 0 instead of 1, and Wine 11.0
  without the fork's NULL check crashes in `text_source_get_u32_char()` (the crash vstenv
  reports for SINE Player 1.4.5). A surrogate pair split over two chunks is joined, as on
  Windows. 150 cases per architecture against Windows 10 22H2 (three sources, five calls,
  workspace `projects/dwrite-textsource-693`): 24 differed before (64-bit), none now apart
  from differences that do not depend on the source. Whether a JUCE plug-in draws
  differently was not measured (issue 693).
  The font fallback keeps a variation selector in the range of the character before it, as
  Windows does: U+2764 U+FE0F, U+2600 U+FE0E and U+845B U+E0100 were mapped one character
  short, because the selector has no fallback mapping of its own and ended the range; the
  selector was then left to a call of its own. With five such texts the test has 225 cases
  per architecture; 24 differed before this change, none now. Two differences from Windows
  remain: `AnalyzeScript()` reports script 1 where Windows reports 0 for symbols and emoji,
  and the fallback has no font for emoji (Windows: Segoe UI Emoji) (issue 720)
- **ClearType-style subpixel text** (from Cade / @shibco, `shibco/ableton-linux`):
  a glyph run asking for `DWRITE_TEXTURE_CLEARTYPE_3x1` used to be rendered once in
  greyscale and copied into all three subpixels. DWrite now rasterises the outline scaled
  three times horizontally and filters each row with the five-tap FIR FreeType uses for
  `FT_RENDER_MODE_LCD`; D2D1 blends such runs once per colour channel; GDI takes its
  antialiasing from the prefix rather than the host's fontconfig. Needs the registry keys
  under *Font Setup* in PATCHES.md — without them nothing changes. The one-pixel padding of a
  ClearType glyph's bounds reads the glyph cache under the fontface lock like every other
  cache user: WPF rasterises on its render thread with the fontfaces its UI threads lay
  text out with, and NinjaTrader 8 crashed in the heap while a chart was resized. See
  `Related` for the origin
- **dwrite text layout, backport of the layout rework from Wine 11.1/11.2 and of `HitTestPoint()`
  from 11.21** (21 upstream commits by Nikolay Sivov, 14 for the code and 7 for the tests,
  cherry-picked with their origin; `dlls/dwrite/layout.c` is now identical to upstream master
  except for the fork's `dwrite_fontface_get_glyph_bbox()` arguments and the empty-layout fix
  in the next entry): the script and bidi level
  analyzers run over the whole text, formatted and inline runs are kept in one list, lines come
  from one helper, wrapping modes are supported better, runs are reordered for bidirectional
  text, and `IDWriteTextLayout::HitTestTextPosition()` and `HitTestPoint()` are implemented
  (partially, as upstream; `HitTestTextRange()` stays a stub, upstream too). Fender Studio Pro 8
  called the `HitTestTextPosition()` stub 32 times while loading a song and about 12 000 times
  in a session with heavy clicking; the same load-and-quit run now logs no hit-test message.
  `dwrite_test layout` with the new tests fails once, the known `todo` success of the fork's
  fallback table (`Noto Sans Symbols2`, U+25D4); the same test binary against the previous
  `dwrite.dll` fails 347 times. Studio Pro's menus, toolbar, ruler and transport text and
  `juce8-icon-test` render pixel-identical before and after (issue 567)
- **dwrite: `HitTestTextPosition()` on an empty layout** no longer dereferences a NULL run. A
  layout without text has no effective runs, and the branch for the position after the last
  character read the trailing run unchecked; the backport above brought it in, and upstream
  master has the same lines. A test program calling `HitTestTextPosition(0)` on
  `CreateTextLayout(L"")` faulted at that call; it now gets `S_OK` with the caret at (0,0) and
  the height of the empty line (14.5 for Tahoma 12, the same as a line with text). Text
  editors ask for this with an empty field: TX16Wx crashed as soon as its path field was
  edited. Taken from Mosen333/wine (Martin Osenkov, branch `d2d1-dcomp-11.23-plugins`, LGPL).
  `dwrite_test layout` gives the same result before and after on both architectures (105993
  tests, the one known `todo` success); what Windows returns for an empty layout is not
  measured (issue 768)
- **dwrite: the CJK ranges of the system font fallback** also name Source Han Sans and the CJK
  families of Windows (Yu Gothic UI, MS UI Gothic and Meiryo UI; Microsoft YaHei UI and SimSun;
  Microsoft JhengHei UI and PMingLiU; Malgun Gothic and Gulim) after Noto Sans CJK, and a mapping
  can name up to 16 families instead of four; the entries without a locale, which name the Noto
  families of all four languages on this branch, name the others after them. On a system without
  Noto Sans CJK, Japanese,
  Chinese and Korean text fell back to no font at all and showed boxes although such fonts were
  installed. Measured in fresh prefixes whose host fonts were DejaVu and Malgun Gothic only:
  `MapCharacters()` for U+AC00 gave no font before and Malgun Gothic after; with Noto Sans CJK
  installed the mapping is unchanged. Taken from Mosen333/wine (Martin Osenkov, branch `d2d1-dcomp-11.23-plugins`, LGPL).
  `dwrite_test analyzer` and `font` without a failure and `layout` with the one known `todo`
  success, before and after (issue 769)
- **d2d1**: the bitmap methods that use the D3D11 immediate context take the lock of a
  multi-threaded factory as well. Since the device-context lock of issue 511,
  `ID2D1Bitmap::CopyFromMemory()`, `CopyFromBitmap()`/`CopyFromRenderTarget()`, `Map()` and
  `Unmap()` still ran unlocked on the immediate context of the device, which is not thread-safe.
  vatSys (giang17/wine issue 21) crashed in DXVK's `d3d11.dll` from its map render thread —
  `d3d11 + 0x154b1` behind the batch flush of `SetAntialiasMode()`, `+ 0x15529` behind `Map()`
  in the scratch buffer two days earlier, the same function — while another thread updated a
  bitmap; wined3d's `d3d11` serialises its entry points itself and hid the race in the smoke
  tests of issue 511. `D2D1_FACTORY_TYPE_MULTI_THREADED` promises synchronisation of "the
  factory and the objects it creates", so the four methods now take `factory->cs` (recursive, a
  bitmap call from inside a locked device-context call stays legal). Measured with
  `scripts/repro-520-bitmap-update-race.c` (8 drawing threads plus one `CopyFromMemory()`
  thread, i686, headless): before, DXVK 3 of 3 runs crashed inside DXVK and wined3d crashed in
  `get_scratch_buffer()` once and hung at the first frame once; after, DXVK 4 of 5 runs of 300
  frames and wined3d 3 of 3 runs of 100 frames completed (the remaining DXVK run was at frame 200
  when the 180 s limit hit, no error).
- **d2d1**: a bitmap larger than the device's texture limit is stored at a reduced size instead of
  failing. On Mesa, which limits textures to 16384 pixels, `CreateBitmap()` and
  `CreateBitmapFromWicBitmap()` returned `E_INVALIDARG` for such a bitmap: the 2x filmstrips of
  Plugin Alliance plug-ins built on VSTGUI (226x22826 for THE OVEN, 418x18200, 400x16800,
  144x18228, report by ptfarina) were never created, VSTGUI makes no second attempt, and knobs,
  meters and LEDs stayed blank. When the texture of the full size cannot be created, a drawable
  bitmap (`D2D1_BITMAP_OPTIONS_NONE`, 8 bits per channel) now goes into a texture reduced to
  16384 pixels along each axis that exceeds them (halved while that fails too), its
  data averaged down; `GetPixelSize()` keeps the full size, and drawing samples with normalised
  coordinates, so the bitmap is drawn at its full size at the resolution of the texture (226x16384
  for 226x22826).
  `CopyFromMemory()` averages into the part of the texture the pixels fall on; `CopyFromBitmap()`
  from or to such a bitmap and its use as input of an effect that reads it back on the CPU return
  `E_NOTIMPL`. Target and CPU-readable bitmaps fail as before, and a device that holds the full
  size keeps it (NVIDIA, 32768). What Windows does on a GPU with a limit of 16384 is not
  measured; the reference VM has only software devices. With `draw.exe`
  (`projects/d2d1-large-bitmap-767`, llvmpipe on `:99`) strips of 226x22826 and 20000x64 with one
  colour per frame, created in each of the three ways and filled whole or frame by frame, draw
  every checked frame in its colour; before, all of them failed with `E_INVALIDARG`. The d2d1 test
  fails on the same lines before and after (issue 767). The reduction first started at the limit
  of the feature level, 8192 for the feature level 10_0 devices d2d1 creates for the render targets
  of a factory: on Intel the 540x32670 knob strip of Fuse Audio Labs Bucket-500 2.2.1 was stored at
  540x8192 and its knobs were blurred (report by manub5, giang17/wine issue 52). With `draw.exe 10`
  (feature level 10_0, llvmpipe) a strip of that size is now stored at 540x16384, and so is the one
  of Bucket-500 2.2.1 on Intel UHD (Mesa 26.2.4), whose knobs are visibly sharper: the difference to
  the NVIDIA picture of the same knob went from an RMSE of 0.029 to 0.014 (measured by manub5)
- **d2d1**: `ID2D1HwndRenderTarget::Resize()` on a multi-threaded factory holds the factory
  lock for the whole call. A resize takes the target off the device context, resizes the swap
  chain (or, on the GDI present path, creates a new bitmap) and sets the new target; the lock
  of issue 511 was taken per call, so between the two `SetTarget()` calls another thread saw
  a context without target and pixel format, and `CreateCompatibleRenderTarget()` without a
  format failed with `D2DERR_UNSUPPORTED_PIXEL_FORMAT`. Measured with
  `scripts/repro-577-hwnd-resize-compatible-target.c` (one thread resizes 2000 times, a second
  one creates 16x16 compatible targets; i686 and x86_64, three runs each): Windows 10 fails
  none of 56,088 to 426,458 creates per run; before the fix 82 to 99.9 % of the creates of a
  run failed with 0x88982f80 in 6 of 6 runs, with it none of 2,170 to 3,533 (issue 578).
  Single-threaded factories are unchanged
- **d2d1**: closing a path no longer hangs when resolving overlapping Bézier control triangles
  reaches a triangle one ULP across. Halving such a triangle rounds every midpoint back onto its
  corners, so the half that stays in place is bitwise identical to the segment, its area stays
  tiny but non-zero, and `d2d_geometry_resolve_beziers()` inserted the same point forever —
  `ID2D1GeometrySink::Close()` never returned and the figure grew without bound (134,268 to
  374,781 vertices in 24 s, every split at the same index). The loop now splits the other segment
  of the pair when the chosen one would not change, and leaves the pair alone when neither would;
  only the exact no-change case counts, so every input the old loop finished takes the same path
  as before. Found with the path fuzzer linked from WineHQ bug 60115 (random closed paths on a
  6x6 grid): 2 hangs in 1,000,000 seeds before, none after;
  the d2d1 tests report the same failures before and after on x86_64 and i386. Related upstream
  report: WineHQ bug 60265 (Affinity Designer 3); the depth limit proposed there for crossing
  curves is a separate change (issue 523).
- **d2d1**: the walks of the fill triangulation end on degenerate paths. With points a few ULPs
  apart and subnormal coordinates the orientation tests contradict each other: the walk that
  removes the edges a new segment crosses (`d2d_cdt_cut_edges()`) went around in a circle and
  grew its edge stack at about 3.5 GB/s (14 GB resident after 4 s), or destroyed an edge twice
  or the edge it connects to next and crashed later; a face walk in `d2d_cdt_fixup()` and the
  edge ring in `d2d_cdt_insert_segment()` never closed. The cut walk now refuses an edge it has
  already collected and the edges the caller still needs, the other walks are bounded by the
  vertex and edge counts, and each case skips the segment like the existing failure paths.
  Measured with a fuzzer of random line paths with such coordinates: 87 failures in 20,000 paths
  before (69 out of memory, 16 hangs, 2 crashes), none in 100,000 after; without subnormal
  coordinates none before or after, and none of the new checks fires on those paths. Vanilla
  Wine 11.0 crashed on 1,340 and hung on 12 of the same 20,000 paths (not analysed further);
  WineHQ bug 60115 reports stack overflows in the same triangulation code for FL Studio + Serum 2.
- **d2d1**: the subdivision of overlapping Bézier control triangles is bounded. Splitting a pair
  separates the triangles only where the curves keep apart; where they cross, or run along each
  other, the halves overlap again at every level, and `d2d_geometry_resolve_beziers()` went on
  until a triangle had rounded down to a point, at a depth of about 25 for coordinates in the
  hundreds. Every split shifts the figure arrays behind it and adds a segment that is tested
  against all earlier ones; WineHQ bug 60265 reports a figure of Affinity Designer 3 with a
  cluster of nodes at nearly the same coordinates growing past 900,000 vertices until the process
  ran out of memory. A pair now stops splitting once either segment has reached depth 8, where a
  piece covers 1/256 of its curve (the bound of the patch attached to that bug), and the segment
  count is capped at 16 times the initial count as a backstop. The overlap left at a crossing is
  at most that piece's control triangle. Measured with the bug's reproducer, a rosette of N
  curves whose control points all lie near the centre: with vanilla's single quadratic per cubic,
  the bound holds at depth 8, 162 segments grow to 2,403 instead of further, and `Close()` takes
  38 ms instead of 51 ms for N = 160 (vanilla Wine 11.0: 23 s); in a 1016x1016 render of the
  N = 80 rosette 74 pixels change (0.007 %, single pixels at crossings). The cubic reproducer as
  attached never reaches depth 8 here (maximum 5) and renders identically; the fork closed it in
  52 ms for N = 320 already before this change, vanilla Wine 11.0 needs 507 s. The fuzzers of
  issues 522 and 523 run 1,000,000 integer and 120,000 float paths without a new failure, and the
  d2d1 tests report the same failures as before on x86_64 and i386.
- **d2d1**: the self-intersection pass no longer reports a crossing where two Bézier pieces run
  along the same line. A cubic whose end point coincides with its last control point, or with
  its start point, runs out along a straight line and folds back over itself (with p0 = p2 = p3
  the curve is p0 + 3t(1 - t)² (p1 - p0)); its quadratic pieces lie on that line over each
  other, and so do those of a second such curve on the same line. In the leaves of
  `d2d_geometry_intersect_bezier_bezier()` the points of two such pieces are rounded onto either
  side of the shared line, and `d2d_point_segments_cross()` reported a crossing in about every
  other leaf: one such cubic became 432 segments, a path of four cubics on one line 2,127, the
  overlap loop split those into 9,333, and the triangulation needed 20 s to insert a constraint
  through the cluster (`d2d_cdt_fixup()` with the exact incircle predicate). A leaf is now skipped
  when either chord runs along the other's line within 1e-6 of the coordinate magnitude, as the
  pass already skips coincident segments and parallel lines; the path keeps its 7 segments and
  closes at once. Found with the float path fuzzer of issue 522 (points on the line through two
  earlier points): the fuzzers run 1,000,000 integer and 120,000 float paths with the same
  results as before (no hang or crash; 152, 1,176 and 5,102 failed `Close()` calls in the three runs, before and after; the 20,000 float paths with Béziers close in 26 s instead of 89 s), the d2d1 tests report the same failures on x86_64 and i386,
  and the rosette, crossing-curve and arrow paths of issue 523 render identically except for
  the join of two petals of the cubic rosette that meet with opposite tangents, which no longer
  counts as a crossing (296 of 1016x1016 pixels, by up to 78 of 255).
- **d2d1**: closing a large path takes time linear in its vertex count where three loops of
  `ID2D1GeometrySink::Close()` were quadratic, for every path. `d2d_cdt_generate_faces()`
  classified every face of the triangulation with `d2d_path_geometry_point_inside()`, a ray
  cast over all figure edges (about 2n casts over n edges); the edges are now bucketed by rows
  of the geometry's y-range once per path and a probe is cast over its row only, with the same
  tests, figure bounds included, and a path whose edges mostly share one row is cast over the
  figures directly as before. The grid loop of `d2d_geometry_intersect_self()` cleared its
  array of tested segments with a `memset` per outer segment (a gigabyte of writes for 32,000
  segments); the array now holds the index of the outer segment that last tested each one.
  `d2d_cdt_insert_segments()` scanned all edges for one leaving the start vertex of every
  figure; the cdt now keeps that edge per vertex, the one with the lowest index as the scan
  found it, maintained where edges get their vertices and are destroyed. The results are the
  same: the renders of 29 paths (the rosettes, crossing curves, fold-back cubics and fuzzer
  reproducers of issues 523 and 526, the issue 458 arrow, polylines, polygons, a grid of 200
  small figures) are hash-identical, the d2d1 tests report the same failures on x86_64 and
  i386, and the fuzzers run 1,000,000 integer and 120,000 float paths with the same results
  (no hang or crash; 152, 1,176 and 5,102 failed `Close()` calls, as before; the integer run takes 349 s instead of 414 s). `Close()` of a 32,000-point polyline spanning its height takes 181 ms instead of
  1,335 ms, a 32,000-gon 63 ms instead of 303 ms, a grid of 1,600 polygons of 20 points 55 ms
  instead of 243 ms; at 4,000 points 2.4, 2.6 and 1.9 ms instead of 26, 16 and 6.5 ms. A
  polyline of 32,000 points along one line stays at 2.8 s: every face's probe still meets every
  edge there (issue 528; a winding propagation over the triangulation would be linear for that
  case too, not done). Two more loops of `Close()` scaled badly on the paths Serum 2 fills per
  frame for its oscillator view zoomed in while MIDI plays (one figure, up to 1.77 million
  vertices, 223 units high and up to 1.8 million wide; the plug-in UI froze for seconds): the
  removal of collinear `LINE` vertices moved the rest of the figure down once per removed
  vertex and now compacts the figure in one pass, and the self-intersection grid, capped at 256
  cells per side, put such a path into one row of 256 cells with thousands of segments each and
  now follows the aspect ratio up to 65,536 cells per side and 2^20 in all. Measured with a probe
  in `Close()` in Serum: per million vertices 6.6 s before (5.4 s of it in the intersection
  search), 1.1 s after (0.09 s), the longest `Close()` 14.4 s before, 1.0 s after. What was
  left was the triangulation of the whole path, most of it outside the target, so the view
  still stalled while MIDI played; a probe in Serum then showed the second half of the stall in
  `EndFigure()`, which built the stroke outline of the figure (four vertices and two faces per
  segment: 722 ms and 480 MB for 5.25 million vertices per frame) for a path that is never
  stroked. Both now follow what Windows does, tessellating when it draws: a figure of 16,384
  vertices or more without curves leaves `EndFigure()` without an outline, and the outline of
  the path is built when it is first stroked; a path of that many vertices without curves leaves
  `Close()` without a fill, and its first fill clips the figures (Sutherland-Hodgman) to the
  target of that fill mapped into geometry space with a 4 px margin for the antialiasing ramps
  and runs the self-intersection pass and the triangulation on that part only. A later fill
  that shows a part outside that clip tessellates again, a fill whose clip holds the whole path
  tessellates it whole once. The figures of the path stay as the application built them
  (`Stream()`, `FillContainsPoint()`, dashed strokes), transformed and group geometries reach
  the fill and the outline through the path they wrap, `Tessellate()` and `ComputeArea()` take
  the whole path, and `WINE_D2D_LAZY_GEOMETRY=0` restores the old order (issue 572). In Serum
  at the strongest zoom the per-frame cost in d2d1 for 5.25 million vertices goes from about
  900 ms (outline 722, replay of the segments 83, `Close()` 23, clipped fill up to 50) to about
  160 ms, of which the clipped fill tessellates about 900 vertices; the mid-zoom paths of
  46,000-58,000 vertices, which the 65,536 threshold of the first version still triangulated
  whole in `Close()` at 50-63 ms per frame, are clipped too. `scripts/repro-572-close-collinear.c`
  (workspace): a wave of 2 x 400,000 points over 1,000,000 x 223 units filled into a 1024 x 256
  target closes in 1.5 ms instead of 1,228 ms and fills in 5-15 ms instead of 134-292 ms; 2 x
  32,000 points with a collinear return close in 35 ms instead of 185-316 ms. The clipped fill
  is also the correct one: the faces of a mesh index its vertices with 16 bits (`struct
  d2d_face`, `DXGI_FORMAT_R16_UINT`, as upstream), so the whole-path tessellation of 800,000
  vertices drew wrong triangles from the 65,537th vertex on, kinks along the top edge of that
  wave and, with the view shifted by 500,000 units, nothing at all; the clipped fill stays below
  the limit. Strokes of figures of 16,384 segments or more hit the same limit in their outline,
  before and after this change (issue 575). Below the threshold nothing changes: the lazy
  outline renders pixel-identical to the one built in `EndFigure()` (checked with the threshold
  at 2,048 on strokes of 4,000 and 16,000 vertices), the images of issues 444 and 449 are
  pixel-identical, the d2d1 tests unchanged on x86_64 and i386.
- **d2d1**: closing a path with thousands of Bézier pieces no longer tests every pair of them
  for overlapping control triangles. `d2d_geometry_resolve_beziers()` started again at the first
  piece for each piece and walked the vertex types of the figures to the next, so the pass grew
  with the square of the number of pieces; a second loop, which counts the members of each group
  of coincident pieces in `d2d_geometry_shared_bezier_caps()`, walked to the end of the sorted
  array once per group. Minimal Audio Current 2.4.1 fills, in the tap display of its Cluster
  Delay (preset "Leslied"), thirty-two paths per frame in two groups of sixteen, eight of each
  group holding the rounded rectangles of all taps so far, up to 320 figures and 3,384
  quadratic pieces: its editor ran
  at 4.3-6.5 fps in REAPER with the main thread at 96-100 %, 87 % of that thread's samples in
  d2d1 and about 60 % of those in the pair pass (issue 609). Two control triangles whose bounds
  are apart do not overlap, and both halves of a split lie within the triangle that was split,
  so a pair that is apart stays apart: the pass now keeps the pieces in a list with their
  position and bounds, enters them into the grid of the self-intersection pass and tests a
  piece against the earlier pieces that share a cell with it, in the order of the full pass
  (paths of fewer than 32 pieces walk the list, a piece with a coordinate that is not finite is
  tested against all others, the cells grow until the entries are at most 16 per piece). The
  member loop stops at the tolerance within which the groups were formed. The results are the
  same: a probe build ran the old and the new code on the same figures and compared them byte
  for byte, with no difference: vertices, vertex types and control points after the pair pass
  in 3,936 closes of 100 pieces or more in Current and in more than 300,000 paths of the two
  geometry fuzzers, the pieces that get a curve triangle in 3,200 closes and 160,000 paths.
  The renders of the test paths are pixel-identical, the d2d1 tests fail at the same 30 places
  on x86_64 and i386, and the fuzzers run 100,000 float and 100,000 integer paths without a
  hang, a crash or a failed `Close()`. On Current's paths the pair pass takes 1.6 ms instead
  of 53 ms for 3,000-3,499 pieces; a path of 320 overlapping rounded rectangles
  (`scripts/repro-609-roundrect-bars.py`, workspace) closes in 12.9 ms instead of 52.4 ms, one
  of 1,280 in 325 ms instead of 2.1 s. Current's editor runs at 10.6-12.6 fps with that preset;
  what is left of the frame is spread over the fill antialiasing mesh, the faces of the
  triangulation and the triangulation itself, not addressed here.
- **d2d1**: closing and filling a path of hundreds of small figures looks only at the figures
  near a point, and the edge map of the fill antialiasing spreads its keys. After the pair pass
  of issue 609 the frame of Minimal Audio Current's Cluster Delay tap display (thirty-two paths
  per frame, up to 320 rounded rectangles each) was spread over three places that scaled with
  the number of figures or suffered from it (issue 610). The classification of the faces of
  the triangulation and the test of each Bézier control point in
  `d2d_geometry_resolve_beziers()` skip a figure whose bounds do not hold the probe, but looked
  at every figure to find that out; the figures, and the runs of a figure's edges in each row of
  the edge table, are now sorted by the left side of their bounds with the greatest right side
  so far, a binary search finds the last one that starts at or left of the probe, and the walk
  back ends where that greatest right side lies left of it. Every figure visited gets the same
  bounds test and edge loop as before and the crossings are summed, so the result is the same;
  the index is rebuilt when an inserted control point grows the bounds of a figure, and paths
  of fewer than 16 figures keep the walk over all figures.
  `d2d_device_context_fill_aa_expand()` looks every edge of the fill mesh up in an
  open-addressing map keyed by `(lo << 32) + hi + 1`; the search started at the key modulo the
  map size, and the search loops of the first two passes alone were 10 % of the time in d2d1.
  It now starts at the upper half of the product of the key and 2^64 / phi, scaled to the map
  size; the map is only read by key, so the mesh is the same. A probe build computed old and
  new results side by side: no difference in 24,000 fill meshes of that view (and 116,000 of
  another), in every face and control point probe of about 40 s of each view, and in 400,000
  paths of the geometry fuzzers. The renders of the test paths are pixel-identical, the d2d1
  tests fail at the same 30 places on x86_64 and i386, the fuzzers run 300,000 paths without a
  hang, a crash or a failed `Close()`. In 15-s profiles of the REAPER main thread the fill
  antialiasing mesh goes from 2,058 to 1,079 samples, the face classification from 1,925 to
  683 (plus 304 for the row table with its runs), the control point test from 562 to about
  370; a path of 1,280 overlapping rounded rectangles closes in 166 ms instead of 325 ms, one
  of 320 in 10.6 ms instead of 12.9 ms. Current's editor runs at 12.5-14.7 fps with that
  preset (10.6-12.6 before, 4.3-6.5 before issue 609); what is left is mostly the constrained
  Delaunay triangulation of the paths, 44 % of the time in d2d1, with no local fix.
- **d2d1**: a path of many figures is closed by its groups of figures that lie apart, not as
  one triangulation. `Close()` ran self-intersection, the overlap of control triangles and the
  constrained Delaunay triangulation over the whole path, so the triangulation spanned the gaps
  between the figures: it merged them across the gaps, built and classified the faces there and
  threw them away. In a 30-s capture of the sink input of Minimal Audio Current's Cluster Delay
  tap display (preset "Leslied", thirty-two paths of 28 to 320 rounded rectangles per frame)
  77 % of the figures overlap no other figure with their bounds and the largest group has ten
  (issue 610). Figures whose bounds lie apart cannot cross, share a curve segment or contain
  each other; they are now grouped by their bounds (control points included, with a margin of
  the tolerance within which two curve segments count as the same), each group goes through
  the steps as a path of its own, and the fills are appended. The self-intersection pass tests
  the segment pairs it tests on the whole path, so the figures come out the same. Paths of
  fewer than 16 figures are closed whole as before, `WINE_D2D_FILL_GROUPS=0` does that for
  every path. Two sort orders that left ties to chance (coincident curve segments with the
  same x, crossings at the same parameter) are fixed first, without which the same figures
  gave different curve triangles depending on the path around them; and the duplicate fill
  vertices are removed in one pass instead of moving the array for each (1,280 overlapping
  rounded rectangles close in 129 ms instead of 165 ms). The result is not the same triangles:
  a probe build closed all 21,432 paths of the capture both ways, and the figures, fill
  vertices and curve triangles are identical byte for byte, while the triangles differ in 8,339
  of the 9,306 paths closed by groups, where the Delaunay criterion has no preference and in
  which slivers along the outline count as inside. The filled area differs by 2e-8 in the
  median and 3.5e-4 at most, relative; rendered at eight times the size, the 32 paths of a
  frame differ in 650 pixels altogether. On random paths of degenerate figures in 2 to 12
  clusters, sampled against the winding numbers of their input, the groups fill 956,318 of 94
  million sample points wrongly and the whole path 1,461,210. The d2d1 tests fail at the same
  30 places on x86_64 and i386; 350,000 paths of the three geometry fuzzers (one of them new,
  for clusters of figures) close without a hang, a crash or a failed `Close()`. Closing the
  paths of twelve captured frames takes 45.0 ms per frame instead of 70.5 ms; Current's editor
  runs at 15.8-17.3 fps with that preset, 13.1-14.7 with the switch off in the same session
  (REAPER main thread at 84 % of a core both times). The largest single item left in d2d1 is
  the fill antialiasing mesh.
- **d2d1**: two curve segments count as the same curve only within a thousandth of their
  size. The test that spares identical arcs the intersection pass and the splitting of their
  control triangles, and gives them one curve triangle or none (the stroke caps JUCE puts into
  two figures of a path), compared their points within 1e-4 of the coordinate, 0.0256 at x 256.
  The two sides of a figure thinner than that passed it as well, and so did the neighbouring
  pieces of a curve that was split down to that size. In Minimal Audio Current's Cluster Delay
  tap display a bar 2 wide and 0.036 high at x 254 was filled without its two ends and with a
  triangle that reached the bar above it (visible 300 times enlarged): the first and the last
  point of the figure lie one float apart, the two arcs at each tip counted as an arc and its
  reverse and were left unsplit, their chords crossed, and the triangulation cut one constraint
  with the other. Moved to x 1254 the bars lost all their curve triangles and a tenth of their
  area (issue 611). The points now also have to lie within a thousandth of the size of the
  smaller segment; two control triangles that are both no larger than the tolerance are still
  not split against each other, which the old test did on the side. The search for the members
  of a group of coincident segments looked within 1e-4 of x where the point test allows 1e-4 of
  the larger of x and y: a pill at x 7 to 19, y 17 to 23 and its reverse moved by 0.001 fill
  nothing but slivers, and the curve triangles of one cap were filled; it uses the tolerance
  of the point test now. Sampled against the winding numbers of the input, the fill of 64 paths
  of two captured frames of Current is wrong at 376 of 1.74 million points instead of 5,970,
  that of 600 random paths of thin and stacked rounded rectangles at 2,020 of 799,488 instead
  of 8,065. Closing the paths of twelve captured frames takes 47.2 ms per frame instead of
  43.2 ms, with 16 % more curve triangles, the arrow icon of issue 458 2.3 ms instead of
  1.8 ms; paths of 4,000 glyph or polygon segments take what they took. The d2d1 tests fail at
  the same 30 places on x86_64 and i386; 100,000 paths of the three geometry fuzzers close
  without a hang or a failed `Close()`.
- **d2d1**: a convex figure that stands alone is filled with a fan. `Close()` took every path
  through the self-intersection pass, the overlap pass of the control triangles and the
  constrained Delaunay triangulation, although a convex figure has nothing for them to find:
  its segments do not cross, its control triangles lie outside its chords next to each other,
  and no triangulation has to find out which side of an edge is inside. In Minimal Audio
  Current's Cluster Delay tap display 1,710 of the 3,024 rounded rectangles of a frame stand
  alone once the paths are closed by their groups, and closing them took 15.2 ms of the
  46.6 ms of a frame (issue 614). A path of one figure, and a group of one figure of a larger
  path, is now tested for convexity and filled with a fan around the mean of its vertices, one
  triangle per edge, plus the curve triangle of every curve segment; the figure is left as it
  is. The test uses the exact orientation predicate and is strict: the outline turns the same
  way from every edge to the next and goes around once, the mean of the vertices lies inside
  every edge, and every control point lies outside its own chord and not outside the two
  neighbouring edges. A line of a float or two does not count as an edge: in 18 % of the
  figures the corners take up the whole height of the rounded rectangle and the straight side
  left between them comes out one float long and pointing backwards. What fails the test
  goes through the steps as before, as do polygons of three or four vertices;
  `WINE_D2D_FILL_FAN=0` disables the fan. A probe build closed every figure the fan fills the
  old way as well: on the 384 paths of twelve captured frames the fan fills all 20,522 figures
  that stand alone, and for the 16,865 without a line of one float the figure after `Close()`
  and the curve triangles are the same byte for byte; the 3,657 others came out of the old way
  with 18 to 40 vertices instead of 10 and 16 to 38 curve triangles instead of 8. Sampled
  against the winding numbers of the input, the fill of the 384 paths is wrong at 2,370 of
  10.45 million points instead of 2,371, that of 3,000 random paths of one convex or nearly
  convex figure at 45,431 of 13.8 million instead of 46,801. Rendered in original size, the 32
  paths of a frame differ in 2,226 of 627,768 pixels; against the coverage computed from the
  input the old way is off by more than 64 of 255 in 41 of them and the fan in 10, because at
  a bar with sides of one float the old way left out whole pixels of the edge (0 drawn for a
  coverage of 93 to 109). The sum of the errors over those pixels is 29,403 with the fan and
  27,830 without: a triangle antialiases its own edge only, and the fan divides two pieces of
  a cap along a line to the centre of the bar, so the pixels beside it come out up to 23 of
  255 too bright. Sixteen rounded rectangles, pills, ellipses and a hexagon are closer to a
  rendering sixteen times the size scaled down than before (sum of the errors 1,598 instead
  of 1,923 in original size), a 64-gon 113 instead of 4,239. Closing the paths of the twelve
  frames takes 35.5-36.0 ms per frame instead of 49.0-49.7 ms; a rounded rectangle, an
  ellipse or a pill as a path of its own closes in less than 0.5 µs instead of 3-7 µs, faster
  than the fill cache finds it, which such a path no longer enters. The d2d1 tests fail at
  the same 26 lines on x86_64 and i386; 350,000 paths of the three geometry fuzzers close
  without a hang, a crash or a failed `Close()`. Current's editor in REAPER (project state of
  issue 610, Direct2D renderer) runs at 17.1-18.7 fps, mean 17.9, and at 14.5-16.6, mean
  15.6, with the switch off in the same binary (two runs of 30 s each, in turn); the REAPER
  main thread takes 77 % of a core instead of 83-84 %.
- **d2d1**: the triangles of a fan know the neighbouring outline edges in the fill
  antialiasing. Every triangle of the fill mesh is antialiased against its own outline edges:
  each of its three weights is linear over the triangle, the pixel shader turns it into a
  distance in pixels and takes the smallest coverage, and the weight of an edge inside the
  fill was a constant. An outline edge of the next triangle that passes a pixel within half a
  pixel was not seen. The fan of the entry above divides two pieces of a cap of a narrow bar
  along a line to the centre of the bar, nearly parallel to them: in a bar 2 wide and 7.6
  high of Minimal Audio Current's tap display the two pixels below the upper cap came out at
  255 and the two above the lower cap at 247, for 244 and 224 in a rendering sixteen times
  the size scaled down (issue 616). The weight of an interior edge now carries the distance
  to the line of the outline edge that meets the triangle's own at their common vertex, the
  tangent at that vertex for the chord of a curve, where the outline turns towards the fill
  there and the triangle lies on the inner side of the line; shader and vertex layout are
  unchanged. Only the triangles of a fan get it: applied to all triangles the weights
  darkened single pixels of glyph paths (22 of 422 changed pixels more than 16 of 255
  worse, 163 drawn for a coverage of 254), and with the fan rule 450 glyphs are
  pixel-identical. `WINE_D2D_FILL_AA_NEIGHBOURS=0` disables the weights. The four pixels of
  the bar come out at 253 and 235. Sum of the errors against the scaled-down rendering, in
  original size: 129 bars of the capture 8,603 instead of 10,303 (8,817 without the fan),
  sixteen rounded rectangles, pills, ellipses, a hexagon and a 64-gon 1,534 instead of 1,710.
  Against the coverage computed from the input the 32 paths of a captured frame change in
  1,521 pixels, 1,482 of them closer to it and 39 further away by at most 8 of 255; the sum
  of the errors falls from 23,034 to 15,553, and against the same paths closed without the
  fan it is 30,923 for 36,831 over 2,815 pixels. Building the meshes of twelve frames takes
  164 ms instead of 158 ms; Current's editor in REAPER runs at 17.4-17.5 fps with the weights
  and at 17.6 without. The d2d1 tests fail at the same 26 lines on x86_64 and i386.
- **d2d1**: a part of a fill thinner than a pixel is drawn by the area it covers of each
  pixel. The coverage of a fragment of the fill mesh is the smallest of the areas the outline
  edges of its triangle leave of the pixel, each taken as if it were the only edge; two
  edges on opposite sides of a figure that pass through the same pixel leave less than
  either. In Minimal Audio Current's tap display a bar 2 wide and 0.09 high, whose long
  edges lie 0.03 and 0.06 from the pixel centre, came out at 134 of 255 for a coverage of 21,
  and a second bar 0.045 high, 0.1 below that centre, added 102 for 10 through the skirt of
  its upper edge: the two pixels they share were drawn at 182 and 181 for 31 and 21
  (issue 615). The connected parts of the fill mesh that lie within a strip 1.5 pixels wide
  are now clipped to the pixels they touch, triangle by triangle, and drawn as one quad per
  pixel in place of their triangles and skirts; the weight of the quad rises by 1 from left
  to right and is the area less a half at the centre, which the pixel shader turns into
  that area, so shaders and vertex layout are unchanged. The curve triangles along such a
  part are added as their curves cut into chords and left out of the curve pass, and a
  pixel that several such parts of one fill reach is drawn once with the sum. A curve
  triangle belongs to the part both ends of its curve lie on, the neighbouring vertex
  standing for one the triangulation left out of the mesh a float or two away; if a curve
  triangle that is drawn cannot be assigned, no part of the fill is drawn this way.
  `WINE_D2D_FILL_AA_THIN=0` disables it, and the 384 paths of twelve captured frames then
  render pixel for pixel as before. The two pixels come out at 30 and 18; the path they
  belong to sums to 9,488 grey values for 9,358 (15,613 before) with no pixel more than 64
  too bright (40 before). Over the 384 paths 47,643 pixels change: against the coverage at
  16 by 128 points per pixel the sum of the errors is 89,801 for 1,034,007, 45,060 pixels
  are closer and 2,583 farther, and 1 pixel is more than 64 too bright for 2,136. 2,087
  figures of those frames below 1.6 high, each on its own, against the areas computed from
  the input: 12,373 for 131,528. 600 paths of thin and stacked rounded rectangles: 12,338
  for 347,510; 1,000 paths of one convex figure: 6,636 for 164,491; 270 glyphs of DejaVu
  Sans at 6, 9 and 13 pixels: 417 for 7,995 at 396 pixels. Where the new value is farther
  from the coverage, a second figure reaches into the pixel whose share is not drawn (a
  bar 2 wide and 2.4 high leaves a pixel beside the flank of its cap at 0 for a coverage
  of 61, before and after), which the excess of the thin figure had made up for. Left as
  they are: parts of more than 256 vertices or 256 pixels, such as a line thinner than a
  pixel and longer than that. On the NVIDIA card the pixels differ from llvmpipe by 2 of
  255 at most, and filling the 32 paths of a frame takes 20.1 to 20.2 ms at best for 20.0
  to 20.9. The d2d1 tests fail at the same lines before and after on x86_64 (30 failures),
  and at those lines on i386.
- **d2d1**: the wedge between the two skirts of a Bézier curve triangle is filled at its
  control point. A curve triangle whose control point lies outside the fill gets a skirt
  across each of its two control edges, so that the antialiasing ramp carries on past the
  curve where the triangle is thinner than the ramp. Each skirt reaches outward at a right
  angle to its own edge, and the edges turn at the control point by as much as the curve
  piece does: the wedge between the skirts belonged to neither. Next to a curve piece
  smaller than a pixel the control point lies within the ramp (0.08 pixels outside the
  curve for a corner of radius 1), and a pixel whose centre fell into the wedge was not
  drawn: beside the cap of a bar 2 wide and 2.44 high in Minimal Audio Current's tap
  display a pixel came out at 0 of 255 for a coverage of 61 (issue 619). The wedge is now
  closed with a fan of up to four triangles around the control point, as far out as the
  skirts reach. The fan starts and ends on the outer vertices of the two skirts, so that
  the rasteriser gives a pixel centre on a common edge to one triangle (with edges that
  merely ran along those of the skirts a pixel was drawn twice, 157 for a coverage of 93).
  Its texture coordinates do not continue the mapping of the triangle: the shader takes
  the implicit function over the length of its gradient for the distance, which several
  lengths of a small triangle away from it is half the distance and less (55 drawn in a
  pixel the figure does not reach). With u = 0 the function is a plane, and each triangle
  of the fan carries the distance from the tangent of the circle of curvature the curve has
  halfway along, at the point of the circle the triangle faces. A triangle that holds no
  pixel centre is left out, and so is the fan where the curve is more than 0.75 pixels from
  the control point. The triangles of an arc get none, their corner lies 0.41 radii outside
  the curve: `FillEllipse()` and `FillRoundedRectangle()` render as before.
  `WINE_D2D_CURVE_CORNERS=0` leaves the wedge open, and the 384 paths of twelve captured
  frames then render pixel for pixel as before. The pixel comes out at 71. Over the 384
  paths in original size 18,998 pixels change: against the coverage at 16 by 128 points per
  pixel the sum of the errors is 60,685 for 289,525, 14,630 pixels are closer and 3,768
  farther (125 of them by more than 4, 7 by more than 16), 2 pixels are more than 64 off
  for 385 and 14 more than 32 too dark for 2,832. At 150 %: 36,891 for 255,535 at 14,990
  pixels, none more than 64 off for 389. 1,072 figures of those frames, each on its own:
  4,330 for 13,694 at 2,210 pixels, none farther by more than 4. 270 glyphs of DejaVu Sans
  at 6, 9 and 13 pixels: 430 for 1,393 at 52 pixels, at twice the size 53 for 638 at 33.
  Ellipses of four `ArcSegment`s with radii from 1 to 3: 52 for 521 at 36 pixels. The rings,
  discs and mixed shapes of the curve edge test program are pixel-identical. In the two
  pixels that are farther by more than 32 the old value was drawn by a second primitive (55
  became 111 for a coverage of 57); the figure beside the first has a line of one float
  between two corner curves, the case of issue 620. On the NVIDIA card the twelve frames
  give 59,521 for 289,344, and filling the 32 paths of a frame takes 20.5 to 21.1 ms at
  best for 20.0 to 20.3 with the switch off in the same binary. The d2d1 tests fail at the
  same 26 lines with the switch on and off, on x86_64 and i386.
- **d2d1**: the seam of a curve that ends on a fill vertex left out of the mesh is
  recognised. The fill antialiasing looks up the corners of every curve triangle among the
  fill vertices and marks the mesh edge between two of them as a seam: the curve triangle
  is drawn on top of it and antialiases itself, so the edge gets no skirt. A vertex a float
  or two from another one can be left out of the mesh, the outline then runs through the
  other; rounded rectangles have such lines where two corners take up a whole side, and so
  has a figure closed by its last segment a float away from its start. A curve that ended
  on the vertex left out was looked up with an edge no face has, the seam stayed unmarked,
  and the edge got a skirt in addition to the curve triangle (issue 620). The corners are
  now looked up as the neighbouring vertex that is in the mesh, as the assignment of curve
  triangles to the thin parts of a fill does. Since the entry above a pixel there was drawn
  by the fan and by that skirt: beside the cap of a bar 2 wide and 1.26 high of Minimal
  Audio Current's tap display 111 of 255 for a coverage of 56, now 72. The 384 paths of
  twelve captured frames in original size change in 51 pixels: against the coverage at 16
  by 128 points per pixel the sum of the errors is 711 for 1,743, 40 pixels are closer and
  11 farther (2 by more than 16, none by more than 32), none is more than 64 off for 10. At
  150 %: 1,775 for 4,419 at 138 pixels, none more than 64 off for 18. Single figures of
  those frames, glyphs, large shapes and small arcs render pixel for pixel as before. Where
  the new value is farther, the skirt had made up for something else: two figures a
  fiftieth of a pixel apart share a pixel and are blended, not added (211 became 180 for a
  coverage of 222), or the pixel lies beside a cap, where the ramp of a curve this small is
  brighter than its area. The d2d1 tests fail at the same 26 lines on x86_64 and i386.
- **d2d1**: a pill from `FillRoundedRectangle()`, a rounded rectangle whose corners take up a
  whole side, no longer has dark pixels inside the figure. The fill of a rounded rectangle has
  eight vertices on its straight edges, and where two corners take up a whole side the two
  vertices on that side are the same point. The fill antialiasing finds the mesh edge an arc
  runs along by the positions of its two ends and found the first of the two vertices; the
  chord of the arc that starts on the second one stayed unmarked and was taken for a piece of
  the outline, so the fill ramped down towards it inside the figure, and the face without an
  area on the opposite side put a skirt on top of the arc (issue 632). The faces now take one
  vertex for both and a face without an area is dropped; two such vertices a float or two
  apart are put on the same point. A pill of 7.5 by 7.32 with radii 3 and 3.66 had two pixels
  inside the figure at 133 and 177 of 255, now 255. Of 80 small pills 26 had a pixel inside
  the figure more than 32 too dark, none has now; over the 345 pixels that change the sum of
  the errors against the area coverage falls from 9,131 to 2,262, and the largest errors at a
  radius of 3 are +19 and -4 for +59 and -122. Pills whose corners take up the whole width,
  rounded rectangles that are an ellipse and those with radii above half of both sides gain
  as much (8,807 to 1,593, 14,310 to 3,565 and 15,008 to 2,733 over 48 shapes each). Rounded
  rectangles whose corners are smaller than the sides, the same pill as a path, `FillEllipse()`
  and ellipses as paths render pixel for pixel as before. The d2d1 tests fail at the same 26
  lines on x86_64 and i386.
- **d2d1**: the wedge between the skirts of two curve triangles is filled at the point their
  curves share. Each skirt ends on the normal of its own control edge through the end point of
  the curve; where the tangent turns in that point the two normals differ, and on the outside
  of the turn a wedge that wide belonged to neither skirt, so a pixel centre in it got no
  coverage (issue 633). The quadratic pieces arc segments and cubics are cut into do not meet
  at the same tangent: those of an ellipse of four arc segments with radii 3 and 3.66 turn by
  1.3 degrees where two segments meet, and with its centre on a pixel centre the pixel beside
  its right point came out at 0 of 255 for a coverage of 126, now 126. The wedge is filled
  with one triangle between the common point and the outer vertices of the two skirts, which
  carries the distance from the tangent there, moved inward by 1/24 of the curvature; a
  triangle that holds no pixel centre is left out, and a turn of more than a sixteenth counts
  as a corner and is left alone. `WINE_D2D_CURVE_JOINTS=0` leaves the wedges open. The 384
  paths of twelve captured frames of Minimal Audio Current's tap display change in 357 pixels
  in original size, every one of them closer to the coverage: the sum of the errors is 1,378
  for 13,998, none is more than 64 off for 47 (a dot with radii 1 and 1.84 had the pixel
  beside its right point at 0 for 112, now 111). At 150 %: 730 pixels, 2,147 for 39,173, none
  more than 64 off for 260. Single figures of those frames, glyphs, large shapes,
  `FillEllipse()` and `FillRoundedRectangle()` render pixel for pixel as with the switch off,
  the d2d1 tests fail at the same 26 lines on x86_64 and i386, and filling the 32 paths of a
  frame takes 20.4 ms at best for 20.5 with the switch off. Not covered: the same wedge
  between the skirts of two straight outline edges, at the corners of the polygon a path of
  very small arcs is drawn as.
- **d2d1**: the wedge between the skirts of two straight outline edges is filled at a corner of
  the fill. Every straight outline edge gets a skirt for its antialiasing ramp, at a right angle
  to the edge; where two edges meet in a corner that points outward the skirts end on different
  normals, and a pixel centre in the wedge between them got no coverage (issue 635). Next to a
  right angle that is a quarter of a pixel at most, next to the corners of a polygon that stands
  for a curve close to a half: a 24-gon of radius 6 had the pixel beside a corner at 0 of 255
  for a coverage of 119, and a path of very small arcs, whose pieces are filled as their chords,
  had the pixel below a pill with radii 1 and 1.22 at 0 for 113. The wedge is filled with one
  triangle between the corner and the outer vertices of the two skirts; it carries the distance
  from the line through the corner, moved inward by what the outline falls back from it over the
  width of a pixel. A straight edge that meets a curve gets the same triangle towards the skirt
  of the curve triangle (0 for 102 above a pill with radii 3 and 3.66). A turn of more than 143
  degrees is left alone, and `WINE_D2D_FILL_AA_CORNERS=0` leaves all the wedges open. Regular
  polygons of 3 to 24 sides and a star at radii 1.5 to 6 change in 269 pixels: the sum of the
  errors against the area coverage is 1,168 for 7,203, and no pixel is drawn 0 for a coverage
  above 32, for 82. Pills as paths: largest errors towards dark -4 for -113. Glyphs of DejaVu
  Sans at 6 to 13 pixels: 1,149 for 2,281 over 136 pixels. Single figures of twelve captured
  frames of Minimal Audio Current's tap display: 16 pixels, all closer. Those frames as a whole
  change in 758 pixels, 7,499 for 23,421, 4 more than 64 off for 69; 175 of the pixels are
  farther from the coverage, 169 of them within reach of more than one figure of their path:
  where figures overlap, the outline of their union is jagged below the size of a pixel, and
  the skirts and the new triangles of its tiny edges lie on top of each other (four dots that
  cover 60 of a pixel together came out at 107; 28 pixels are more than 32 too bright for 8;
  see the entry on the dents of the outline below). Large shapes, `FillEllipse()` and
  `FillRoundedRectangle()` render as before, the d2d1 tests fail at the same 26 lines on x86_64
  and i386, and filling the 32 paths of a frame takes 21.1 ms at best for 20.6 with the switch
  off.
- **d2d1**: the fill antialiasing bridges the dents of the outline. The skirts of two straight
  outline edges that meet in a corner pointing inward overlap beyond it; next to a deep corner
  that is close to what the two edges cover together, but where the outline is merely jagged
  below the size of a pixel the skirts of edges a hundredth of a pixel long fan out in every
  direction and lie on top of each other. The union of figures that overlap with almost the
  same border has such an outline: four dots of Minimal Audio Current's tap display on one
  baseline that cover 60 of 255 of a pixel came out at 107, now 76 (issue 637). A vertex at
  which the outline turns inward is left out of the outline the skirts are made for while it
  lies within 1/16 of a pixel behind the line between its neighbours, and the triangle in
  between carries the ramp of the new skirt up to the fill; at a shallow inward corner that
  remains, the two skirts end on the line halfway between their normals. Slots between two
  figures stay. `WINE_D2D_FILL_AA_BRIDGES=0` keeps every vertex. Bottom edges in steps of
  1/64 to 1/8 pixel change in 90 pixels, the sum of the errors against the coverage is 1,360
  for 2,866; polygons with a polygon for a hole 134 for 228. The 384 paths of twelve captured
  frames of the tap display change in 759 pixels: 13,486 for 16,922, 9 pixels more than 64
  off for 59. Glyphs change in 56 pixels (458 for 536); polygons, pills, large shapes and
  single figures of the frames in none. The d2d1 tests fail at the same 26 lines on x86_64 and
  i386, and filling the 32 paths of a frame takes 21.3 ms at best for 21.2 with the switch
  off. Over every pixel of the paths with overlapping figures the sum of the errors hardly
  moves (788,249 for 789,235): most pixels that are too bright there are drawn by a face of
  the mesh that does not know the outline edge of the face next to it, and three of the four
  pixels of the issue stay where they were (190 for a coverage of 55, the skirt of a curve
  triangle that lies inside the union).
- **d2d1**: the faces of the fill mesh take the outline edges at their corners. A triangle of
  the fill mesh was antialiased against its own outline edges, and one of a fan against those
  next to its own as well; a face of the triangulation that touches the outline in a corner
  only had none, and every pixel centre in it was drawn at full coverage however close to the
  outline. Five pixels along the side of a bar in a frame of Minimal Audio Current's tap
  display came out at 255 for a coverage of 151 (issue 638), and a pixel next to the short
  straight side of a small rounded rectangle at 234 for 175 (issue 636). A face now takes,
  for the weights its own edges leave unused, the half planes of the outline edges that end
  in its corners -- only where the fill of the edge lies on the side of the face and the
  outline, followed from the corner in both directions, stays inside the half plane for as
  far as the face reaches along the line within a pixel of it; where the outline folds back
  along the line, as around a slot between two figures, the edge is not taken.
  `WINE_D2D_FILL_AA_FACES=0` leaves the faces with their own edges. The 384 paths of twelve
  captured frames of the tap display change in 5,969 pixels: the sum of the errors against
  the coverage is 49,168 for 113,999, 2 pixels are more than 64 of 255 off for 229 and 187
  more than 32 for 1,011; 448 pixels are farther from the coverage, by 3,137 in all, 363 of
  them within reach of more than one figure, and 53 are more than 32 too dark for 24. Over
  every pixel of the 96 paths with overlapping figures: 769,674 for 788,249. Single figures
  of the frames 5,892 for 9,454 over 581 pixels; glyphs of DejaVu Sans at 6 to 13 pixels
  2,029 for 5,554 over 199 pixels, at 11 to 24 pixels 1,385 for 7,991 over 420; standing
  pills 101 for 604, largest error +25 for +59, and the four pixels of issue 636 at their
  coverage; small arcs 119 for 208. Regular polygons and large shapes do not change. The d2d1
  tests fail at the same 26 lines on x86_64 and i386, and filling the 32 paths of a frame
  takes 23.3 ms at best for 22.0 with the switch off.
- **d2d1**: the corner bound at a corner of the outline that points inward is taken from the
  half planes of its two outline edges. A face of the fill mesh that touches the outline in a
  corner only, without a half plane of an outline edge near it, was limited by the distance to
  that corner, as if an edge ran through it at a right angle to the pixel. At a corner that
  points inward that is wrong both ways: the fill reaches around the corner, and the two pixels
  at the inner corners of an "M" of DejaVu Sans at 6 pixels came out at 150 of 255 for a
  coverage of 238; beside one of the two edges the distance to the corner is larger than to the
  edge, and the pixel beside the stem of a "T" at 24 pixels right under its bar came out at 252
  for 143 (issue 637). The pixel shader now takes 1 minus the area of the notch in the pixel,
  the part outside both half planes, from the parts outside each, blended by the angle between
  the two normals; a curve counts with its tangent, the model holds as far as both edges stay
  within an eighth of a pixel of their lines, and corners with an edge shorter than 0.15 pixels
  or a turn below 15 degrees keep the plain bound. The two normals and that reach travel in the
  bits of `corner_on`, so the vertex keeps its size. `WINE_D2D_FILL_AA_NOTCHES=0` keeps the
  plain bound. The 384 paths of twelve captured frames of Minimal Audio Current's tap display
  change in 1,196 pixels: the sum of the errors against the coverage is 10,702 for 24,720, 6
  pixels are more than 64 off for 45 and 62 more than 32 for 290; at 150 % 18,819 for 36,813.
  Over every pixel of the 96 paths with overlapping figures 765,483 for 769,674. Glyphs of
  DejaVu Sans at 6 to 13 pixels 2,453 for 7,380 over 299 pixels, at 11 to 24 pixels 1,615 for
  9,067 over 593, none more than 64 off for 19 and 27; regular polygons and stars 788 for
  1,298, all in the stars; two star shapes 84 for 41 over 57 pixels, none more than 16 off.
  Single figures, pills, small arcs and the curve test images do not change. The d2d1 tests
  fail at the same 26 lines on x86_64 and i386, and filling the 32 paths of a frame takes
  23.2 ms at best for 22.5 with the switch off.
- **d2d1**: an outline edge of a face that ends at a corner that points inward gives way to the
  notch near that corner. A face ramps down towards its own outline edges as if each went on
  beyond its ends; where an edge ends at a notch the outline turns into the fill, and the pixel
  at an inner corner of a "+" of DejaVu Sans at 13 pixels came out at 154 of 255 for a coverage
  of 204, one in a captured frame of Minimal Audio Current's tap display at 144 for 238 (issue
  639). Beyond the corner the edge now bounds nothing, and up to a quarter of a pixel from it
  the face takes the union of the two half planes of the notch, fading back to the edge over
  the next quarter. `WINE_D2D_FILL_AA_NOTCH_EDGES=0` leaves the edges as they are. The 384 paths
  of twelve captured frames of the tap display change in 259 pixels, 4,026 for 6,621; glyphs of
  DejaVu Sans 947 for 1,580 (6 to 13 pixels) and 462 for 1,327 (11 to 24 pixels); polygons and
  stars 530 for 877; the curve test images do not change. The d2d1 tests fail at the same 26
  lines on x86_64 and i386; filling a frame takes as long as before.
- **d2d1**: hairline gaps between two outline edges are zipped in the fill antialiasing mesh. Two
  figures of a path that stand a hundredth of a pixel apart leave a slot in the outline of their
  union; each side was antialiased on its own and the two partial coverages were blended where
  the path covers their sum: 190 of 255 for a coverage of 253 between a bar and the figure
  beside it in Minimal Audio Current's tap display (issue 639), where such slots held 492 of the
  607 pixels more than 32 too dark. Straight outline edges that face each other across less than
  1/64 pixel for at least a quarter of a pixel now meet in one vertex at each end of the gap, and
  the walls become interior edges; a closed gap adds at most 4 of 255 to the pixels along it.
  `WINE_D2D_FILL_AA_GAPS=0` leaves the gaps open. The 384 paths of twelve captured frames change
  in 4,897 pixels: the sum of the errors against the coverage is 22,514 for 46,360, 13 pixels are
  more than 64 off for 43 and 176 more than 32 for 565; at 150 % 19,966 for 51,554, 1 more than
  64 off for 95. Glyphs, shapes, polygons, pills, small arcs and the curve test images do not
  change. The d2d1 tests fail at the same 26 lines on x86_64 and i386, and filling the 32 paths
  of a frame takes 24.7 ms at best for 23.4 with the switch off.
- **d2d1**: the fill antialiasing takes the area a curve leaves of the half plane at its
  tangent. The pixel shader turned the distance of a pixel centre from the outline into the area
  of the pixel inside a straight edge at that distance; a curve falls back from that line within
  the pixel, and what lies between the two was counted as covered. At the round ends of the
  figures 2 pixels wide in Minimal Audio Current's tap display 130,425 pixels of twelve captured
  frames came out 8.1 of 255 too bright on average and 16,619 by more than 16, which is 78 % of
  the pixels of those frames that were more than 16 too bright (issue 642). A curve triangle now
  takes the distance to its curve to second order and a face the gradient of the distance to the
  curve at a seam, and both take off the mean height of the curve over its tangent across the
  pixel, curvature / 24 for a pixel the tangent crosses along the grid; a piece of the outline
  answers only for the part of the pixel it runs along itself. `WINE_D2D_CURVE_AREA=0` switches
  it off. Over every pixel of the 384 paths of the frames the sum of the errors against the
  coverage is 1,116,626 for 1,714,234 and 4,884 pixels are more than 16 too bright for 21,288; of
  the 149,733 pixels that change none is more than 16 farther. More than 16 too dark are 2,811
  for 2,366: where two figures share a pixel their coverages are blended, and the excess had
  hidden part of what that leaves out (issue 641). Glyphs of DejaVu Sans 16,666 for 21,828 (6 to
  13 pixels) and 14,585 for 23,379 (11 to 24 pixels) at the pixels that change, 15 of them more
  than 16 farther; rounded rectangles 11,011 for 39,021, small arcs 6,043 for 20,083; the larger
  fills of the curve test images are as close or closer to the area coverage and to the
  rendering of Windows 10. The d2d1 tests fail at the same 26 lines on x86_64 and i386, and
  filling the 32 paths of a frame takes 25.0 ms at best for 25.1 with the switch off.
- **d2d1**: a pixel that two walls of the outline share gets what they cover together. The
  primitives of a fill are blended one over the other; where two figures of a path stand less
  than a pixel apart, or along the two sides of a slot, the fill covers the sum of what lies
  behind each wall, and the blend of the two coverages lacks their product: 175 of 255 for a
  coverage of 228 in the gap between a bar and the rounded top of the figure beside it in
  Minimal Audio Current's tap display (issue 641), where 1,882 of the 2,811 pixels more than 16
  too dark in twelve captured frames were of this kind. Such a pixel now gets a third primitive,
  a quad that carries the two coverages and what the fill covers; the pixel shader gives it the
  coverage that brings the three to the fill, for the opacity of the brush. The walls are the
  straight outline edges and the Bézier curve triangles on the outline; a pixel centre inside
  both walls, a third wall across the two, arcs and corners that point outward are left as they
  are. `WINE_D2D_FILL_AA_SHARED=0` switches the quads off. Over every pixel of the 384 paths of
  the frames 1,361 are more than 16 too dark for 2,811 and 453 more than 32 for 1,164; of the
  4,363 pixels that change the sum of the errors is 22,996 for 70,106, and 14 are more than 16
  farther. Glyphs of DejaVu Sans 496 for 1,054 (6 to 13 pixels) and 896 for 1,805 (11 to 24
  pixels); with a brush of opacity 0.5 the frames 10,079 for 16,644. Shapes, rounded rectangles,
  small arcs, polygons and the curve test images do not change. The d2d1 tests fail at the same
  26 lines on x86_64 and i386. Filling the 32 paths of a frame of the tap display, with about
  17,600 walls, takes 26.3 to 26.8 ms at best for 24.9 to 25.0 with the switch off, and 30.5 to
  30.8 ms for 27.2 to 27.6 on average.
- **d2d1**: the search for the pixels two walls of the outline share follows a straight wall row
  by row and stays on the render target. It visited every pixel of the box around each wall: up
  to n * n / 2 for a straight wall of n pixels at an angle, also where the box lay outside the
  target, and with a test of the wall at every visit once the box of all walls was larger than
  1024 x 1024 pixels. The time of a `FillGeometry()` of an outline that runs past the target
  grew with the square of the zoom. vatSys with a live connection fills such outlines at close
  zoom: one fill kept a core busy for seconds and held the lock of the multi-threaded factory,
  so the map stalled and every other window that draws with Direct2D waited (giang17/wine issue
  42, wine-dev issue 732). A straight wall whose box holds more than 64 pixels is now walked
  along its line, a few columns per row, and of every box only the part on the target is
  visited; a curved wall still visits that part as a whole. On a 1280x800 target a triangle
  with two long edges, zoomed 1, 4, 16 and 64 times about one of its corners, takes 0.12, 0.05,
  0.05 and 0.05 ms per fill for 0.50, 6.64, 100.45 and 1599.17 ms, a polygon of 512 edges 6.03,
  11.96, 4.88 and 0.50 ms for 5.71, 18.61, 68.52 and 778.17 ms; the targets are byte-identical.
  So are the 2192 renderings of the frames of Minimal Audio Current's tap display, glyphs,
  scallops, overlapping figures and shapes. Filling the 32 paths of a frame of the tap display
  takes 26.7 ms at best before and after, and the d2d1 tests fail at 26 lines on x86_64 and
  i386 as before.
- **d2d1**: a notch of the fill outline is taken at the size of a pixel. At a corner that points
  inward the faces take the union of the half planes of its two outline edges, but the two
  edges say where the outline goes only as far as they are long, and where two figures of a
  path cross, their curves are cut into pieces as short as it happens: an edge of 0.04 pixels
  at the tip of the notch between two overlapping dots of Minimal Audio Current's tap display,
  after which the outline goes on along the same curve. Such a corner fell under the minimum
  edge length and kept the plain corner bound, 167 of 255 for a coverage of 231, which only
  the skirts of the curve triangles inside the fill covered up (issue 637). An edge shorter
  than an eighth of a pixel now gives no direction: the line of that side goes through the
  first outline vertex at least that far from the corner. The reach of either side is
  followed along the outline for as long as it stays within an eighth of a pixel of the line,
  and two lines that run back on each other with the fill on either side count as a slit. In
  the pixel shader a seam and the plain bound of the other end give way at a notch as a
  straight outline edge does, and under the skirt of the other edge of a notch narrower than
  a right angle the face takes the share that the blend with that skirt makes the union (226
  for a coverage of 191 before). `WINE_D2D_FILL_AA_NOTCH_REACH=0` switches it off. Twelve
  captured frames: 1,791 pixels change, the sum of their errors is 16,353 for 28,188, 345 are
  more than 16 closer and 54 farther; over every pixel 1,073 are more than 16 too dark for
  1,361 and 17 more than 64 for 46. At 150 % 13,927 for 31,086, glyphs of DejaVu Sans 870 for
  1,116 (6 to 13 pixels) and 430 for 614 (11 to 24 pixels), 80 paths of overlapping round
  figures 205 for 405. Shapes, single figures, polygons, pills, small arcs and the curve test
  images do not change. What is left is a face with the half plane of a neighbouring outline
  edge next to a notch (issue 640).
- **d2d1**: the curve triangles that lie inside the fill are not drawn. Where the figures of a
  path overlap, the curves of one run through the area of another; the mesh is that of their
  union, faces fill the area of such a curve triangle, and drawn on top of them it covered
  that area a second time and carried its antialiasing skirt 0.75 pixels into the fill. A
  brush that is not opaque showed it: with an opacity of 0.5, 6,612 pixels of twelve captured
  frames of Minimal Audio Current's tap display were more than 16 of 255 brighter than the
  opacity times the coverage and 1,918 more than 32; 1,414 and 224 now, the sum of the errors
  over every pixel 568,300 for 732,803. 80 paths of overlapping ellipses, circles and rounded
  rectangles: 42 for 538 and 7 for 181, sum 9,268 for 26,317. With an opaque brush the skirt
  came out where the fill is narrower than its reach, 192 for a coverage of 55 below a dot
  0.85 pixels high, 88 now (issue 637); the opaque frames change in 1,104 pixels, sum of their
  errors 7,908 for 10,918, with 85 more than 16 closer and 29 farther, at 150 % 8,574 for
  12,204. A curve triangle with an edge in the mesh and none of them on the outline is left
  out; `WINE_D2D_CURVE_INSIDE=0` draws them all. It goes together with the entry before:
  without the notches at the size of a pixel the opaque frames got worse (13,650 for 11,595).
  Glyphs, shapes, single figures and the curve test images have no such triangle and do not
  change. With both entries the d2d1 tests fail at the same 26 lines on x86_64 and i386, and
  filling the 32 paths of a frame takes 27.8 ms at best of twenty runs for 27.5 with both
  switches off (medians 29.2 and 28.7; an earlier series 27.4 for 26.8).
- **d2d1**: a half plane that a face of the fill mesh takes from an outline edge at one of its
  corners gives way at the notch the outline leaves it at. The outline is followed along the
  line of such a half plane for as far as the face reaches, and a pixel reaches half a pixel
  beyond the face that holds its centre: where the outline left the line right there, at a
  corner that points inward, fill lies beyond the line and the half plane darkened it, 173 of
  255 for a coverage of 201 beside the notch between two overlapping figures of Minimal Audio
  Current's tap display. Of the 414 pixels of twelve captured frames that the half planes left
  farther from their coverage than the faces without them, 220 lay within three quarters of a
  pixel of such a corner, by 3,385 of 3,991 in all (issue 640). The outline is now followed on
  for half a pixel past the end of the face, to the vertex after which it leaves the half plane
  or runs back along the line; if that vertex is a notch, the weight of the half plane carries
  its place and its code, and the pixel shader takes the union of the half plane, cut by the
  edge of the notch that runs along it, and the half plane of the edge the outline leaves along,
  up to a quarter of a pixel from the vertex and fading out over the next eighth. That edge is
  taken as the secant over half a pixel of the outline, since the curves of two round figures
  that cross fall back from their tangents (with the tangent 150 pixels end up farther by 996 in
  all, with the secant 118 by 741). `WINE_D2D_FILL_AA_PLANE_NOTCHES=0` switches it off. Twelve
  captured frames: 329 pixels change, the sum of their errors is 3,069 for 5,533, 90 are more
  than 16 closer and 8 farther; over every pixel 1,004 are more than 16 too dark for 1,112 and
  235 more than 32 for 285, 4,838 more than 16 too bright for 4,810. Against the faces without
  half planes 306 pixels are farther now, by 1,325 in all, and 5 of them by more than 16 for 90.
  At 150 % 337 pixels, 2,484 for 6,766, 109 more than 16 closer and none farther. With a brush
  of opacity 0.5 324 pixels, 2,829 for 2,958. Glyphs of DejaVu Sans change in 9 pixels of 810
  renderings (115 for 150), the corpus of dented outlines in 2 (25 for 27), 80 paths of
  overlapping round figures in 12 (118 for 105). Shapes, single figures, polygons, pills, small
  arcs and the curve test images do not change. A half plane has room for one notch: where the
  outline leaves it past either end of the face, the nearer one is taken. The d2d1 tests fail at
  the same 26 lines on x86_64 and i386.
- **d2d1**: a face of the fill mesh that holds no pixel centre gets no half planes. Such a face
  yields no fragment, so its weights are never read, and where the figures of a path overlap
  most faces are such slivers: 74,553 of the first 100,000 faces of a frame of Minimal Audio
  Current's tap display that were to be given half planes. Finding the half planes, with the
  walks along the outline, is most of what they cost. A pixel centre within 1/64 pixel of a face
  counts as inside; `WINE_D2D_FILL_AA_FACE_PIXELS=0` gives every face its half planes. Every
  rendering of the sets of the entry before is bit for bit the same with and without. Filling
  the 32 paths of a frame takes 26.8 ms at best of sixteen runs for 27.7, and with the entry
  before, whose walks past the end of the face cost 0.8 to 1.2 ms without this one, 27.0 ms at
  best of twenty for 27.5 with both switches off (medians 28.6 and 28.7).
- **d2d1**: the degenerate paths that failed `ID2D1GeometrySink::Close()` with `E_FAIL` close as
  on Windows. Of a million random closed paths on a 6x6 integer grid 152 failed and lost their
  figures, of 120,000 paths with float coordinates a few ULPs apart or below `FLT_MIN` 6,278;
  Windows closes all of them (reference VM, same binaries). Four causes, traced with probes in
  the triangulation: a line of zero length (two consecutive identical points) meeting a Bézier
  made `d2d_geometry_add_bezier_line_intersections()` divide zero by zero, and the check
  `t < 0 || t > 1` let the NaN through as a vertex that sorted after every other one and left the
  triangulation contradicting itself (duplicate edges, a vertex connected to itself, a vertex
  without edges) — every one of the 152 integer failures; the range checks of the bezier-line
  and line-line intersections now reject NaN. Coordinates below `FLT_MIN` make the exact
  orientation and incircle predicates contradict each other; `Close()` flushes them to zero
  (within 1.2e-38 of it). On an inconsistent triangulation the ring walk of
  `d2d_cdt_insert_segment()` accepted a sector that was not the triangle the segment leaves
  through, and the cut walk went around the whole outline back to the start vertex, where the
  caller connected the vertex to itself; the sector is checked against the face and a walk that
  returns to its start skips the segment without destroying anything. A vertex left without
  edges by a skipped constraint skips the segments starting there instead of failing the path
  (the faces are classified by a point inside them, so only the fill along those segments is
  off). Result: 0 of 200,000 integer, 20,000 float-with-Bézier and 100,000 float paths fail (32,
  1,176 and 5,102 before; without the sector and walk checks 3 and 6 of the float paths would
  still); 29 regular paths render hash-identically, the d2d1 tests report the same failures on
  x86_64 and i386. Tests `test_close_zero_length_line` and `test_close_subnormal_coordinates`.
  The fuzzers count failed `Close()` calls (`DONE fail=N`, `scripts/d2d1-fuzz/run.sh` sums them)
  and `scripts/d2d1-fuzz/windows-job.bat` runs them in the reference VM (issue 525).
- **d2d1**: a fill or text drawn on a device context without a target reports `D2DERR_WRONG_STATE`
  instead of crashing. `FillRectangle()`, `DrawGlyphRun()`, `DrawText()`, `DrawTextLayout()` and
  `FillOpacityMask()` reached `d2d_device_context_draw()`, which bound `&target.bitmap->rtv` with
  `target.bitmap` NULL (address 0x20) and crashed in `d3d11_device_context_OMSetRenderTargets()`;
  `FillRectangle()` lost its check when it got its own rectangle geometry instead of going
  through `FillGeometry()`, the text and opacity mask entry points never had one. All of them
  now set the error with the tags of the first offending call, as `Clear()`, `DrawBitmap()`,
  `DrawGeometry()` and `FillGeometry()` do and `test_no_target()` expects, and
  `d2d_device_context_draw()` refuses a context without a bitmap target itself. The d2d1 test
  binary used to die in `test_no_target()` with exit status 5 and no summary line (the tests
  queued after it on that thread went unrun); it now ends with 20,701 tests on x86_64 and 20,676
  on i386 and the same failures as before. 29 paths render hash-identically (issue 527).
- **d2d1**: command list recording stores the variable-size fields of a command — the glyph indices,
  advances, offsets and run description of `DrawGlyphRun()`, the rectangles and perspective
  transform of `DrawBitmap()`, the offset and rectangle of `DrawImage()`, the rectangles of
  `FillOpacityMask()` — as offsets into the recording buffer instead of pointers. The buffer grows
  with `realloc()`, so every pointer stored before a move pointed into freed memory and `Stream()`
  replayed whatever was there. Measured with `scripts/repro-566-command-list-realloc.c`
  (`DrawBitmap()`, `DrawImage()` and `FillOpacityMask()` with known rectangles, then N
  `FillRectangle()`, streamed into a checking sink): on x86_64 from N = 10, on i386 from N = 100 all
  six rectangles were wrong, and with `WINEDEBUG=warn+heap` (freed blocks filled with `0xfeeefeee`)
  on i386 already at N = 0, since the recorded commands themselves move the buffer; without the heap
  fill `DrawImage()` received the colour of the brush a later `FillRectangle()` had copied into the
  freed block. The replay into a bitmap target reported `S_OK` throughout — nothing crashed, the
  wrong rectangles were drawn silently. Now all 24 runs (both architectures, N up to 10,000, with
  and without the heap fill) replay the recorded values, and `d2d1_test d2d1` (llvmpipe) fails in
  the same places before and after on x86_64 and i386. Backport of 02cfacf0d5b, 4334512575c and
  84a272b472e from Wine 11.17 (an allocation failure while recording puts the list into the error
  state instead of writing through a null pointer; the brush created for `FillGeometry()` is no
  longer released early when its opacity brush cannot be created; a brush creation failure sets the
  error state in one place) and of acc02fd6c89 from Wine master after 11.21, without the
  `DrawSpriteBatch()` recording, which needs the sprite batches 11.0 does not have. None of the
  measured applications (Serum 2, EPROM, Current, Studio Pro 8) records command lists; the change is
  preventive (issue 566).
- **d2d1 / wined3d**: the masks of glyph runs go into a ring buffer that the pixel shader reads,
  no longer into a texture. Each run used to upload its mask and then draw, and the card waited
  at every change from an upload to a draw, about 5 us with the NVIDIA driver, wherever in the
  texture the mask went. The buffer is written with `D3D11_MAP_WRITE_NO_OVERWRITE`, which
  wined3d serves from mapped memory without a command in between. For that wined3d no longer
  replaces the buffer object of a buffer with itself after such a map: D3D10 and D3D11 map the
  whole buffer, so every map invalidated all the views of it, and with that the ring took 28.8 ms
  per frame. 1420 small text draws into an HWND render target take 7.5 ms per frame for 15.4 ms in
  a 64-bit process and 11.8 ms for 16.4 ms in a 32-bit one (RTX 2000 Ada, driver 580.196.07).
  In vatSys a repaint of 20 or 40 flight strips takes about 6.2 ms for 10.3 ms, and scrolling them
  the same; while the window is resized a repaint takes 22.6 ms for 20.6 ms, with less CPU
  time of the whole process. Studio Pro 8 and Serum 2 draw little text this way and gain nothing
  to speak of. Both are identical to the pixel, and so are 120 pictures of text on llvmpipe; the
  d2d1, ddraw, d3d8, d3d9, d3d10core and d3d11 tests give the same results before and after. On
  the NVIDIA card single pixels of crowded pictures differ by one step of 255, less than the
  build before differs from itself with other pictures drawn first.
  `WINE_D2D_GLYPH_BUFFER=0` brings the texture back (issue 748)
- **d2d1**: consecutive pieces of text drawn with a solid brush go to the card together.
  Every glyph run, and with `DrawText()` of single characters every character, was a draw
  of its own: an upload of its coverage, one of the pixel shader constants (they held the
  place of the coverage), one of the quad, and about 15 state changes. vatSys draws the
  labels of its radar tracks one character per `DrawText()`, 390 a frame with 30 tracks,
  and its main map ran into the limit of the wined3d command stream thread. Runs are now
  collected until something else is drawn or a clip, layer, target or blend mode changes;
  their coverage goes up in one piece, each quad carries the place of its coverage and its
  colour, and one draw shows them all, three for ClearType, one per colour channel. A
  frame of vatSys with 30 tracks takes 194 draws and 550 buffer maps instead of 556 and
  1752. With 100 moving tracks on a map of 2892x1945 under Xwayland (RTX 2000 Ada) the map
  runs at 60 frames per second instead of 34, the command stream thread at 73 % of a core
  instead of 96 %. 1420 single characters in a 32-bit program take 1.2 ms instead of
  11.6 ms. Text with a gradient or bitmap brush is drawn run by run as before. A quad lies
  on the pixel grid and is drawn without edge antialiasing, which had scaled the outermost
  pixels of a run by a hair less than 1: in 11 of 192 test pictures up to 6 pixels differ,
  by one step of 255. `WINE_D2D_GLYPH_BATCH=0` switches it off. New test
  `test_draw_text_order()` (issue 758)
- **d2d1**: `DrawText()` keeps the text layouts of short texts. Every call made a new
  DirectWrite layout, about 22 of the 23 us it takes for a single character in a 32-bit
  process. The factory now keeps up to 512 of them, for texts of up to 32 characters, and
  finds them by the text, the size of the rectangle and every property of the text format:
  applications change the alignment of a format between two calls. Formats with a trimming
  sign, a font fallback or a font collection of the application are left out, and so are the
  GDI compatible measuring modes. 1420 single characters take 1.5 ms instead of 32.8 ms in a
  32-bit and 1.2 ms instead of 29.5 ms in a 64-bit process. The thread that draws the main
  map of vatSys takes 47 to 48 % of a core with 100 moving tracks instead of 77 to 80 %, and
  25 to 27 % instead of 43 to 45 % with 60. 192 pictures with 2000 texts each, whose formats
  change all the time, are byte-identical in both architectures.
  `WINE_D2D_TEXT_LAYOUT_CACHE=0` switches it off. New test `test_draw_text_format_changes()`
  (issue 758)
- **d2d1**: a filled geometry realization keeps the antialiased meshes it was drawn with.
  Every `DrawGeometryRealization()` built the mesh of the fill again, with some twenty
  working arrays allocated, cleared and freed. vatSys makes one realization per track symbol
  and draws it for every track and history dot with a transform of its own. A realization
  keeps up to 512 meshes and finds them by the geometry, both transforms of the draw, the DPI
  and the size of the target; a process keeps at most 64 MiB of them, a 32-bit process
  16 MiB. With 100 moving tracks the thread that draws the main map of vatSys takes 35 to
  39 % of a core instead of 44 to 49 %, with 60 tracks 20 to 23 % instead of 24 to 30 %, and
  the whole process 149 to 158 % instead of 163 to 179 %. 300 small symbols at places that
  stay take 2.0 instead of 3.05 ms of the drawing thread per picture in a 32-bit and 1.55
  instead of 2.05 ms in a 64-bit process. Pictures with 300 and 3000 places, some of them
  moving, are byte-identical with and without the cache in both architectures.
  `WINE_D2D_REALIZATION_CACHE=0` switches it off. New test
  `test_geometry_realization_transforms()` (issue 758)
- **dwrite (system font collection)**: the shared factory keeps the system font collection it
  has built. It held only a weak pointer, so the collection was destroyed as soon as the
  application released it, and the next `GetSystemFontCollection()` parsed every installed font
  file again. JUCE fetches and releases the collection on every typeface change: Pianoteq 9
  through yabridge did so twice per second without an open editor, about 1000 faces and 7500
  file mappings each time, and the main thread of its host stayed at 65 % of a core; about 3 %
  now (issue 350)
- **d2d1, wined3d (HWND render targets)**: a window of an `ID2D1HwndRenderTarget` keeps its
  content between partial repaints and shows its first frame. The swap chain always uses
  `DXGI_SWAP_EFFECT_SEQUENTIAL`: with `DISCARD`, an application that redraws only the changed
  part (VSTGUI) got stale pixels around it, and in Garritan CFX and ARIA the menu bar and the
  transport controls kept the picture of the previous tab. Top-level windows of this kind stay
  on the GDI present path, because their first present through GL is not visible and a window
  painted once in `WM_PAINT` stayed black until it was resized (issue 208)
- **d2d1 (combining geometries)**: `ID2D1Geometry::CombineWithGeometry()` and `Outline()` are
  implemented; both were stubs. Combining covers all four modes for operands made of
  axis-parallel rectangles and the intersection with a convex operand, and returns the outline
  of the result instead of single rectangles; two operands that are not convex still give
  `E_NOTIMPL`. JUCE 8 intersects its clip list this way for partial repaints and used the empty
  path the stub left behind as a layer mask, so the component stopped updating: text and caret
  in the login page of EPROM - Memory Rites appeared only after a resize (issue 178).
  `Outline()` returns a single figure that does not cross itself with its curves and flattens
  everything else; Cubase 15 draws the rounded corners of its start-up splash with it (issues
  323, 335). The simplified contour of a rounded rectangle has its corner arcs in the right
  place: they bulged outwards, and a 20×20 rectangle with radius 4 had an area of 415.01
  instead of 386.27 (issue 218)
- **d2d1 (colour contexts, bounds and hit tests)**: `ID2D1ColorContext` and the five methods
  that create one are implemented, with an ICC profile generated from primaries and transfer
  function where the application supplies none; bitmaps return the context they were created
  with, and the Color Management effect uses it. SynthEdit asks for an scRGB context four times
  at start and fell back to unmanaged colour. `GetWidenedBounds()` returns the bounds of the
  fill widened by the stroke and its miter limit, which is never too small, instead of
  `E_NOTIMPL`. `StrokeContainsPoint()` takes the dashes of the stroke style into account, where
  a point in a gap used to count as a hit
- **d2d1 (`D2D1_DRAW_TEXT_OPTIONS_CLIP`)**: text drawn with this option is confined to its
  layout box; the option was ignored. Fender Studio Pro 8 draws its whole interface with it and
  wrote several hundred "Ignoring options 0x2" messages per run
- **d2d1 (layers, opacity and copy blend)**: `CLSID_D2D1Opacity` exists and `DrawImage()` draws
  it, and `D2D1_PRIMITIVE_BLEND_COPY` replaces pixels instead of blending over them. JUCE 8
  uses both for the opacity of components; without the effect it skipped the operation, and
  highlights of tabs stayed on the screen after the pointer had left (Pianoteq). A layer
  honours the antialias mode of its geometric mask,
  `D2D1_LAYER_OPTIONS1_INITIALIZE_FROM_BACKGROUND` and `D2D1_LAYER_OPTIONS1_IGNORE_ALPHA`
- **d2d1 (gradient interpolation)**: gradients are interpolated the way Windows does it. A
  gradient stop collection stored its interpolation mode, gamma, colour spaces and extend mode,
  but the shader used none of them: colours were always interpolated with premultiplied alpha
  and clamped at the ends. A gradient made through `ID2D1RenderTarget`, which is what JUCE uses,
  takes straight alpha on Windows, so translucent fills came out too bright: (41,96,112) instead
  of (34,69,82) in the middle of a spectrum curve. Now straight and premultiplied alpha, gamma
  1.0, sRGB and scRGB before and after the interpolation, wrap and mirror are honoured, and
  stops are used in the order of their position. Of 48 strips measured against Windows 10, 37
  differed by more than 1 of 255, up to 255; now none does (issue 826)
- **d2d1**: ordinary fills keep the antialiased meshes they were drawn with. Every fill built the
  mesh of its shape again, also when the same shape was drawn at the same place in every
  picture; that was 77 to 88 % of the time of a solid fill. The cache of the geometry
  realizations now takes them as well, and finds them by their content: the vertices, faces and
  curves of the fill, both transforms, the DPI and the size of the target. An application that
  makes its paths again for every picture profits too. A mesh is kept the second time it comes
  up, so shapes that move or change cost a hash only. The process has one such cache; when the
  budget it shares with the realizations is used up (64 MiB, 16 MiB in a 32-bit process), the
  meshes not used for the longest time go, of whichever window. A path of 64 Bézier pieces takes
  17 us instead of 124 in a 64-bit and 31 instead of 214 us in a 32-bit process, small circles and
  rounded rectangles 1.4 instead of 3.9 and 1.7 instead of 6.0 us; fills that never repeat take
  0 to 3 % longer, very small ones in a 32-bit process 5 %. Cymatics Hotline in REAPER takes 79
  to 82 % of a core instead of 92 to 93 % with a pixel-identical picture; Korg Trinity, Minimal
  Audio Current, Serum 2 and EPROM - Memory Rites take the same as before. 600 random pictures are
  byte-identical with and without the cache in both architectures (all measured on llvmpipe).
  `WINE_D2D_FILL_MESH_CACHE=0` switches it off. New test `test_fill_mesh_cache()` (issue 836)
- **d2d1**: hollow figures are left out of the fill. A figure that begins with
  `D2D1_FIGURE_BEGIN_HOLLOW` is not part of the filled area, but the test whether a triangle or a
  point lies inside the path counted it: fills lost triangles or got some in empty places, and
  `FillContainsPoint()` and `ComputeArea()` were wrong. Filled figures were also cut where a
  hollow one crosses them, which changed their antialiasing. Windows 10 draws 400 random paths
  with hollow figures, with and without curves, exactly like the same paths without them; here
  353 of the pictures differed, 399 paths in `FillContainsPoint()` and 320 in `ComputeArea()`
  (64-bit). Now `ComputeArea()` agrees for all of them, and so do the pictures and
  `FillContainsPoint()` in both architectures when both paths are closed the same way
  (`WINE_D2D_FILL_GROUPS=0` and `WINE_D2D_FILL_FAN=0`; which shortcut a path takes depends on
  its number of figures). wine-stable 11.0 has the error too. No application is known that shows
  it. New test `test_fill_hollow_figures()`, which passes on Windows 10 (issue 837)
- **d2d1**: a figure of two curves that stands apart no longer spoils the curves of the whole
  path. Such a figure has two vertices, and the triangulation stored none for fewer than three.
  In a path of 16 or more figures, which is closed by the groups of figures that lie apart, the
  corners of its curve triangles were then missing, and the antialiasing gave up the seams
  between curves and faces for every figure of the path. Of 100 random paths of up to 36 figures
  with curves, 16 had more than 20 pixels off by more than 64 of 255 from the computed coverage;
  now 1 has, as with `WINE_D2D_FILL_GROUPS=0`. The error came with the closing by groups on
  16.11.2026. No application is known that shows it. New test `test_fill_two_curve_figure()`,
  which passes on Windows 10 (issue 840)
- **d2d1**: `FillContainsPoint()` follows the curves of a path and uses the tolerance. It took
  every curve for the line between its ends, so points between the two got the wrong answer, and
  it ignored the tolerance. For ellipses and rounded rectangles it was a stub that returned
  `E_NOTIMPL`, and for rectangles the tolerance applied before the transform. Now a point is
  inside, as on Windows 10, when it lies in the filled area or less than the tolerance away from
  the outline of a filled figure, after the transform. Of 624554 points in 400 random paths 12427
  were wrong, now none is. Near a curve the limit is met more exactly than on Windows, which
  flattens the outline first and is up to 0.9 off for a tolerance of 5. A call takes 0.02 us for a
  square and 10 us for a ring of 1000 curves in a 64-bit process, where it took 0.006 and 0.4 us.
  Hit tests of curved shapes depend on this method; no application is known that showed the
  error. Upstream has it too. New test `test_fill_contains_point()`, which passes on Windows 10
  (issue 841)
- **d2d1**: a curve followed by a line in the direction of its chord is filled correctly, and so is
  a path in very small units. `ID2D1GeometrySink::Close()` leaves out vertices that lie on a line.
  It also left out the end of such a curve, which then ran on to the end of the line: of 100 random
  paths with such corners all were drawn wrong, by 115082 pixels altogether. 21654 are left, which
  have another cause (issue 843). Its limit was an area in the units of the path, so a square of
  side 0.0009 had no fill, whatever the transform. The limit is the rounding of the coordinates now,
  and the end of a curve stays. The antialiasing no longer depends on the units either: polygons
  are drawn alike from pixels down to a millionth of the size; curves in paths 0.0001 wide still
  have some errors. The 2192 pictures of the antialiasing corpus are byte-identical, and
  unmodified Wine 11.0 does not have the two errors of `Close()`. No application is known that
  showed them. New test `test_fill_collinear_vertices()`, which passes on Windows 10 (issue 842)
- **d2d1**: a curve that bulges into a shape is no longer filled up to its chord when its control
  point lies beyond a straight edge on the other side, as in a narrow bar with one side curved
  inwards. A curve is filled by the triangle of its ends and its control point, and nothing else of
  the outline may pass through that triangle; curves were split where two such triangles overlap,
  but not where a straight edge runs through one. They are now. In 100 random paths of up to four
  figures with curved corners 25127 pixels were more than 64 of 255 off the computed coverage, and
  2245 are, single pixels at the edges; Windows 10 has 5. `ID2D1GeometrySink::Close()` takes as long
  as before for rounded rectangles and up to 16 % longer for a tangle of curves and lines. Of the
  2192 pictures of the antialiasing corpus 8 change, by 4 or 5 pixels in three paths, which are
  slightly further off than before. Unmodified Wine 11.0 has the error too. No application is
  known that shows it. `WINE_D2D_CURVE_EDGES=0` switches it off. New test
  `test_fill_curve_beside_edge()`, which passes on Windows 10 (issue 843)
- **d2d1: the ConvolveMatrix effect adds up its kernel for runs of pixels** (from GoranKovac,
  giang17/wine pull request 60): JUCE 8 and 9 blur the shadow of a component with 2 x radius
  ConvolveMatrix effects, again for every frame that shows it, and the effect walked the kernel
  for each pixel. In SWAM Percussion Designer this took most of a core while the settings menu
  was open, according to the pull request. The kernel is now added up for a run of up to 256
  pixels at a time, with SSE2 in the 64-bit build, and the passes swap their two buffers instead
  of copying them. The shadow of a 440x800 panel on an i7-5600U with Intel HD 5500, 64-bit: 70.2,
  130.1, 254.9 and 498.4 ms per frame before at a radius of 5, 10, 20 and 40, 15.6, 25.3, 42.9 and
  77.5 ms now; 32-bit: 117.1 to 887.4 ms before, 52.7 to 373.0 ms now. 20000 random pictures and
  kernels give the same result with and without SSE2; with x87 arithmetic, which the 32-bit build
  uses, 579 of them differ by 1 of 255, since the old code rounded in x87 precision. The `d2d1`
  test fails in the same lines as before in both architectures
