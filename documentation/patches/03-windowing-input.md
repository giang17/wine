# Windows, surfaces and input (winex11, win32u, wineserver)

Part of [PATCHES.md](../../PATCHES.md): the changes of this branch to these parts of Wine, one entry
each. *Above* and *below* refer to this file.

- **Two DComp targets on one window**: Windows lets a window carry one target created with
  `topmost` set and one without and composes the topmost tree over the other. Here the two
  swapchains replaced each other on the window, and the transparent parts of the topmost
  one arrived as black: the editor of oeksound soothe3 1.0.6, which draws its spectrum into
  a topmost target 60 times a second and its JUCE interface into the other one, stayed
  black in REAPER (giang17/wine issue 33, reported and analysed by kn9ff). wined3d now
  puts both layers into every frame it presents; a top-level window, which presents
  through GL while it has one target, takes the GDI present while it has both. Measured
  against Windows 10 with two swapchains on one window (opaque blue below, transparent
  with a red and a half transparent green square on top): Windows shows blue, red and
  green over blue (0,128,127) in all six orders of creation and presents, with both layers
  presenting from two threads, and when the second target is created after the first has
  presented; the fork showed one layer or the other -- on a top-level window, with single
  presents, that of the target created first whatever was presented last -- and now gives
  the same values on a child and on a top-level window. Below a target that stands alone
  Windows shows the GDI content of the window where the tree is transparent (white class
  brush: 255,255,255 and 127,255,127 under the half transparent green; a yellow fill on
  `WM_PAINT`: 255,255,0 and 127,255,0); the GDI present, the one a child window gets, now
  puts the colour of a solid class background brush there, where it showed black. None of
  the nine target windows of Minimal Audio Current, Serum 2, Trinity, Hotline and EPROM -
  Memory Rites has such a brush (JUCE and VSTGUI: none; Chromium: black, and no
  redirection bitmap), so nothing changes for them. Still different from Windows: what
  the window draws on `WM_PAINT` below a single target, the window's content below a
  single target on a top-level window (GL present), leaves below the topmost root while
  the window has both targets, and the error for a second target of the same kind
  (`0x88980800`; the fork lets the new target take the window over and says so in a
  FIXME -- the five applications create one target per window and none on a resize).
  soothe3 1.0.6 itself in REAPER 7.82 shows its interface and, while audio runs, the
  display that follows the signal over it (checked on KWin X11 with an NVIDIA card); its
  log has neither the FIXME for a second target of the same kind nor the one for leaves
  below the topmost root, so it reaches none of these differences while its editor is open
- **winemenubuilder**: a shortcut without arguments no longer produces a desktop entry whose
  `Exec` line ends in an empty `""` argument (backport of 1977760e374 from Wine 11.19). vatSys,
  which registers the `vatsys://` URL protocol, exited silently during its .NET start-up when
  launched with that argument from the desktop icon Wine had generated: no window, no crash,
  nothing in its own error log
- **winemenubuilder**: the waits for the menu-building semaphore and for the parent process
  dispatch the messages that arrive in the meantime; the first message used to end them as a
  failed wait. `winemenubuilder <lnk>` started in a prefix that was not running wrote no entry
  and logged "failed wait for semaphore": `wineboot` starts `winemenubuilder -a -r` at every
  prefix start, which holds the semaphore while it refreshes the file associations, and the
  second process received a window message during that time (the X11 state notification for
  its OLE apartment window, which is a top-level window there, issue 586). On the desktop
  display 0 of 3 cold-prefix runs wrote the entry before and 5 of 5 after; wine-stable 11.0
  fails the same way, 0 of 3 (issue 484)
- **Per-pixel alpha for GPU-painted layered windows**: `DwmExtendFrameIntoClientArea`
  with `margins = -1` asks for full glass, which on Windows makes the client area
  per-pixel alpha capable. Wine stubbed it, so a plugin dragging a bitmap around — Serum
  2's envelope, LFO and macro handles — showed an opaque black box instead of the bitmap.
  Alpha capability is now a property of the window: dwmapi records the request, winex11
  keeps it in the window data, and both the window and its GL child end up on an ARGB
  visual, chosen once when the window is created so no visual switch happens mid-drag.
  A GL drawable released through `ReleaseDC` is parked on the window for the next DC
  instead of being rebuilt every frame. Measured over a 20 s drag: one GL client window
  instead of 8, no sample without a window, no brightness jump in the dragged bitmap.
  On by default; `WINE_ARGB_PIXFMT=0` turns the whole path off without a rebuild. Smoke
  tested across Korg Trinity, EPROM Memory Rites, FL Studio, Fender Studio Pro 8 and
  Ableton Live 12
- **dwmapi**: `DwmEnableBlurBehindWindow()` makes a window transparent where its pixels are. It
  returned `E_NOTIMPL`, and Qt 6 calls it for every transparent window it draws with the GPU: such
  a window came up opaque, so Komplete Kontrol 3.5.5, which draws its menus in a window of the size
  of the screen, turned the whole screen black behind an open menu. The call now makes
  the same request as full glass (entry above), and `fEnable` FALSE takes it back; return
  values for 16 calls with odd arguments are as on Windows 10. Test program with a GDI bitmap, GDI
  fills and a premultiplied DirectComposition swapchain, with and without `WS_EX_LAYERED`: the call
  as Qt makes it gives the colours of Windows 10 in 6 of 6 cases and in none before, on
  llvmpipe and on NVIDIA. What lies behind the window is not blurred, and a call after the window
  has been painted has no effect unless it is layered and painted with GDI. The view popup of
  Dorico 6, which makes the call as well, has round corners now; Vienna Assistant and
  Kontakt 8 are drawn as before (issue 779)
- **winex11**: an application that leaves the maximized state while keeping its window
  rect no longer ends up at the geometry the window manager remembers from before the
  maximize. With the rect unchanged there was nothing to request, so the window manager's
  own restore geometry was adopted; it is now answered once with the application's rect,
  which is where Windows leaves the window. Qt 6.5's `QWidget::restoreGeometry()` does
  exactly this with a snapshot taken while maximized: Dorico 5 dropped out of its maximized
  window on every switch to Engrave mode and every lower-zone toggle and shrank to its
  previous size; it now stays screen-sized, only the maximized flag is gone, which is what
  the application asks for (issue 18 on the public repository)
- **winex11**: fullscreen switches hold against the window manager's own reconfiguration.
  After a decoration or `_NET_WM_STATE` change the first `ConfigureNotify` that carries the
  serial of our configure request but another geometry is the window manager's reaction to
  that change, not its answer; it is no longer adopted, the desired geometry is requested
  once more (Ableton Live 12 came back from F11 smaller by the frame extents every time —
  upstream behaviour up to 11.18). And KWin acknowledges `_NET_WM_STATE_FULLSCREEN` before it
  reconfigures the window: the config from before is now waited out instead of applied, which
  took the window out of fullscreen again (Fender Studio Pro 8 reached fullscreen in about
  half of the attempts, a regression of this branch); DComp window support, backing store; ownerless TOOLWINDOW popups are no
  longer folded into the active window's group, given a transient_for owner, or mapped as
  UTILITY — this fixes sticky, wrongly decorated and always-on-top plugin menus on KDE;
  the opaque black X expose background is suppressed while a GL/D3D client window is taken
  off the screen for offscreen rendering, so the client area no longer flashes black for a
  frame (visible in Ableton Live 12 when toggling the Learn View panel); windows that are
  neither DirectComposition swapchain windows nor layered no longer have an X background
  at all (backport of `73f7ca409a9` from Wine 11.23, which reverts `9339e6cc854`, together
  with `b591edd78a7`, which clears the padding of a window under display mode emulation
  instead): the X server filled a newly revealed area black until the application painted
  it, now it leaves there what was on screen. A test window that paints 400 ms after
  `WM_PAINT` and grows in six steps showed black for 2300 ms in sum when it resized itself
  and for 2381 ms when the window manager resized it (NVIDIA, kwin_x11, 60 fps capture),
  and the previous screen content for that time afterwards, with no black frame; shown
  again after being hidden, four times, 813 ms and none. The suppression above has no
  background left to suppress; a window hidden
  while its map was still unacknowledged no longer stays mapped and unpainted for the
  session (upstream fix for Wine bug 59932, cherry-picked; FL Studio's Browser panel at
  startup); a per-pixel-alpha layered window on a 32-bit visual no longer gets a bounding
  shape on every change of its contour — the compositor composes the alpha itself, and
  the shape update made KWin repaint between the resize and the new image of an
  animated popup, which showed a strip of it or nothing for single frames (FL Studio's
  About fruit, 16 flickers in 36 test cycles against 0); the mask is kept as the input
  shape, so clicks on transparent pixels still pass through, set after the image is in
  place and at most once a second during an animation; since the mask no longer cuts the
  window, the pixels a `ULW_COLORKEY` colour key removes are cleared to transparent in the
  image itself — they stay opaque in the surface, and with the bounding shape gone an
  `UpdateLayeredWindow()` colour key had no visible effect at all (Microsoft Agent's
  characters on a solid box; a 128×128 probe now keeps exactly its unkeyed 64×64 square,
  like vanilla Wine); a colour key given as `PALETTEINDEX` keys nothing, as measured on
  Windows 10, where Wine used to turn it into black and cut away the black pixels
- **Window-surface repaints (win32u, winex11)**: a series of erase-and-repaint races in
  the window-surface path. Flushes are held back while an erase waits for its repaint,
  `XShmPutImage` is waited for before the surface is painted into again, a new surface
  inherits its predecessor's pixels, a move invalidates a top level only when its size
  changes and a child window only when its parent lays it out (see the win32u entry for
  issue 587 below), the xrender PutImage path is flushed, and a client window that will render offscreen is
  created under the dummy parent. Seen as MDI captions going dark during a resize, a
  black toolbar after a menu and a stale MDI client after a drag in SynthEdit 1.5, and as
  a one-frame black flash on a fast resize in FL Studio. An empty surface clip region now
  disables the flush instead of lifting the clip: a top-level covered completely by a
  child with a pixel format has nothing left to flush, and the unclipped flush painted the
  surface over what the child had presented. A plug-in editor embedded by yabridge is
  exactly as large as its top-level, so Mercurial Tones Dagon, which places a Direct3D 12
  child over its whole editor, stayed black there while it rendered in a Wine-hosted DAW
- **winex11, wineserver**: a window painted through `UpdateLayeredWindow()` shows its
  window surface even when a Direct3D swap chain targets it. The client window the swap
  chain puts on the top-level is rendered offscreen, so it no longer covers the surface,
  and the surface region of a layered window without layered attributes keeps its client
  area despite the pixel format. WPF renders a popup through Direct3D 9, hands the frame
  to `UpdateLayeredWindow()` and never presents again; the client window then showed a
  stale frame or undefined pixmap content, and SynthEdit 1.5's menus came up as a copy of
  the screen below them or black once the empty-region flush above was disabled. WineHQ
  bug 60173 reports the same for every WPF menu, tooltip and `AllowsTransparency` window.
- **winex11**: the present blit that `x11drv_client_surface_reblit()` repeats on a
  `VisibilityNotify` is dropped for a window's own swap chain once the window shows
  `UpdateLayeredWindow()` content. WPF creates a Direct3D 9 swap chain for an
  `AllowsTransparency` window, presents it once at start-up and from then on only hands
  frames to `UpdateLayeredWindow()`; the pending blit was replayed on the `VisibilityNotify`
  that follows a resize, over the window surface flushed a moment before, and only the parts
  a later flush covered came back. NinjaTrader 8's welcome window grows from 378×550 to
  902×502 for its trading-mode page and kept an L-shaped hole at its top-left corner (376×127
  plus a 56 px column, 68 744 pixels with alpha 0 in the two measured starts, showing stripes
  or a cyan tint from the undefined pixmap of the resized offscreen client window).
  `scripts/repro-513-ulw-reblit.sh` shows 188 752 magenta pixels of a 902×502 window before
  and 0 after. A child's swap chain inside such a window is still repeated.
- **wineserver, winex11**: a child window of another process with
  `WS_EX_NOREDIRECTIONBITMAP` shows its DirectComposition content over a top-level painted
  through `UpdateLayeredWindow()`, as the DWM composes it on Windows. Such a top-level
  hands out a one-pixel surface rect that keeps GDI out of it and its children, and dcomp
  delivers a tree through GDI; the DC of that child now keeps the top-level's client area,
  also when the child's class has `CS_PARENTDC` and its DC is clipped like the parent's
  (only the top-left pixel showed the tree before, WineHQ bug 58921 comment 16). The
  top-level's surface flush leaves the child alone like any foreign child, also when the
  child carries `WS_EX_TRANSPARENT` (Chromium's "Intermediate D3D Window" does) or
  covers the whole window: an empty surface region no longer means an unclipped flush for
  a layered window. NinjaTrader 8's chat window, a WPF layered window around a
  WebView2 page, showed only its grey background (WineHQ bug 58921). A child of the
  layered window's own process still shows nothing, since it paints into the layered
  surface that the next `UpdateLayeredWindow()` overwrites
- **wineserver, winex11**: an OpenGL child window that draws on demand keeps its picture
  when a window above it in the window tree moves, also when the child belongs to another
  process (four commits from Kuenec, giang17/wine pull request 36). The frame of an
  offscreen client surface is only in the top-level window, at the place the surface had.
  winex11 copies it again when the surface has moved; the server tells the process that
  owns a pixel format window when an ancestor moved it, keeps the DC of another process
  out of the pixel format windows below its window, and invalidates the windows of other
  processes in a subtree that moved. Measured with the test program of the pull request
  (a frame, a movable form, a panel and a 480x300 OpenGL child that draws once and then on
  `WM_PAINT`; 60 captured frames per second, a frame counts when the whole picture
  shows): with the child in the host's process 14 of 180 frames while the form moved,
  now 180 of 180; with the child in a second process 0 of 180 while the host repainted,
  0 of 180 while the top-level moved and 0 of 120 afterwards, now 180, 180 and 120 (Xvfb
  with llvmpipe; on the devel branch with NVIDIA 13 of 180 and 180 of 180 for the first
  case, 0 and 180, 180, 120 for the second). FabFilter Pro-DS 1.32 in FL Studio 26.2.3 follows
  its window: after each of ten moves the picture is identical to the one before the first, in
  three runs each on Intel UHD (Mesa 26.2.4) and on an RTX 3060 with PRIME render offload, with
  build 1664; `d2d1-dcomp-11.22` without the four commits had 4 of 10 on Intel, and on NVIDIA
  10 of 10 with the picture behind the window during the move (tested by manub5, giang17/wine
  issue 58). The pull request also names an OpenGL editor in FL Studio's plug-in bridge and the
  WebView2 panel of iZotope Nectar 4 Voices; these are not measured. The opengl32
  test of rendering into a window of another process, the time until the GDI output of a
  child of another process shows (0.0 to 0.1 s) and `user32:msg` (28 lines) are the same
  before and after; `user32:win` reports no line it did not report before
- **winex11**: an offscreen OpenGL drawable presented through EGL waits for its swap with
  `glFinish()` instead of `eglWaitClient()` before the present blit copies it (from Johnny
  Wishoff, giang17/wine pull request 38). The pull request measured `eglWaitClient()` at
  18-19 ms per swap under Xwayland on NVIDIA, against about 2 ms for `glFinish()`. FabFilter
  Pro-Q 4, whose OpenGL editor is a child window and therefore always offscreen, ran at 37
  instead of 60 frames per second in REAPER for Linux over yabridge, and quitting REAPER
  stopped in `IPlugView::removed()` of the editor in 3 of 3 runs; now 60 frames per second
  and a clean quit in 3 of 3 (Plasma Wayland with KWin 5.27, Xwayland 23.2.6, NVIDIA 580).
  Under X11 both waits give 60 frames per second. The wait itself came in for the black
  Studio Assistant popup of Studio Pro 8 (issue 308); that popup no longer comes up black
  even without any wait (0 of 12 under X11 and under Xwayland), and with `glFinish()` it
  stays at 0 of 12 in both
- **winex11**: an offscreen OpenGL drawable presented through EGL is shown with the frame that
  was swapped, not with the one before (issue 746). An OpenGL or Direct3D child window is
  presented by copying its redirected client window, and with a swap interval the swap lands
  there with the next refresh of the monitor only; `glFinish()` (the entry above) does not wait
  for that. In a row of swaps the copy took the frame before in 297 of 300 cases (NVIDIA 580,
  Xwayland, KWin 5.27): everything was shown one frame late, and the last frame of a row not at
  all until the application drew again (0 of 24 runs, unmodified Wine 12.0-rc2 as well). Such a
  drawable is now swapped without an interval, copied, and the swap returns when the next frame
  of the monitor begins: 300 of 300 and 24 of 24, with 60.1 frames per second for an interval
  of 1 and 30.1 for 2 on a 60 Hz monitor. `eglWaitClient()`, used before `glFinish()`, showed
  the right frame but held every such window at 53 frames per second or less. vatSys, which
  draws each of its map windows without a pause, uses 33 to 35 % of a core instead of 44 %
  with four of them and no aircraft drawn (giang17/wine issue 46). Drawables that are on screen keep
  their interval
- **winex11**: a DC on a window whose top-level belongs to another process takes the
  visual that top-level was created with instead of the default one. The xrender picture
  format follows the DC's visual, and a format whose depth differs from the drawable's makes
  `XRenderCreatePicture` fail with BadMatch, a fatal X error. WebView2's GPU process
  presents a DirectComposition swap chain into its intermediate D3D child window under the
  browser process's tooltip top-level, which carries a depth-32 ARGB visual
  (`WS_EX_NOREDIRECTIONBITMAP`); the GDI present of the first tooltip killed the GPU process
  (Splice INSTRUMENT with WebView2 runtime 154). The visual id is published on the window as
  a property next to the X window id, so the lookup is a client-side `XGetVisualInfo`
  without a round trip.
- **hidparse.sys**: a HID device whose report descriptor lists 32 or more single usages in the first
  input, output or feature item is no longer refused. The array for them grew once, to 32
  entries, and the list of one item ended at 255, so the device did not appear at all. Of 18
  synthetic descriptors with 1 to 5000 usages (`projects/hidparse-limits-684`) 12 were handled
  wrongly before and none is now: up to 629 usages every value lands in its own place, and from 630 on,
  where the 16-bit size of the preparsed data ends, the descriptor is refused. Before, one with
  1000 usages in small items was accepted with its size cut off to 38524 bytes. The HID driver
  test of dinput passes. The report comes from dguedry/vstenv (Komplete Kontrol S88 MK1, 264
  usages in one item); not tested with the device (issue 684)
- **win32u**: `ShowWindowAsync()` returns TRUE for a window of the calling thread. Wine
  shows such a window directly and returned whether it had been visible before, so a
  hidden window gave FALSE although it was shown; the return value tells whether the
  request was started. The OpenGL view of the Waves V17 plug-ins shows its window this
  way and takes a 0 with a last error set for a failure; the editor then went on without
  its frame and read through a NULL pointer. Waves Flow Motion crashed REAPER when it was
  inserted (WaveShell `+0x86b80`), and through yabridge the same fault ended in the stack
  overflow described under *ntdll (exceptions through Unix frames)*. Test program: the
  hidden window of the own thread gave 0 and gives 1, a visible one, windows of another
  thread and an invalid handle are unchanged. Flow Motion's editor opens in REAPER and
  can be operated
- **win32u / wineserver (hook chains)**: a thread keeps the hooks it calls for a hook id
  and asks the wineserver only when the hooks of its queue change; the server counts every
  change in the queue's shared memory (from Kuenec, giang17/wine pull request 36).
  Calling a hook took a server request to start the chain, one for each
  `CallNextHookEx()` and one to finish. FL Studio 2026 sends itself thousands of messages
  per second, and a plug-in that sets a `WH_CALLWNDPROC` hook on its thread puts a hook
  call on each: with the editor of Minimal Audio Current open, 9211 `WH_CALLWNDPROC` calls
  per second (REAPER: 81). FL's main thread went from 14.4 to 11.2 % of one core, the
  wineserver from 8.0 to 4.5 %, the main thread's context switches from 25900 to 7800 per
  second (devel branch, NVIDIA). `SendMessage()` to a window of the own thread with one
  `WH_CALLWNDPROC` hook takes 0.61 µs instead of 10.62 µs (0.35 µs without a hook). The
  order of calls in a chain whose hooks remove themselves is the same as before and as on
  Windows 10; low-level and WinEvent hooks are not cached. `user32:msg` reports the same 28
  lines before and after, `user32:input` the same apart from one line that varies between
  runs
- **win32u / wineserver (layered child windows)**: a child window that is given a bitmap
  through `UpdateLayeredWindow()` shows that bitmap over everything its top-level window
  draws, as on Windows, and is not asked to paint. Before, such a child got a window
  surface and a host window of its own: a window procedure that does not validate (the
  editors of iZotope's plug-ins, according to giang17/wine pull request 36) received
  `WM_PAINT` without end, 124368 in one second in a test program, and no timer of the
  thread ran. The bitmap is now kept and blended over the bits of the top-level window's
  surface for the duration of each flush; the surface never holds it. The server takes the
  child out of the regions its parent and siblings are clipped by and gives it no visible
  region (new paint flag, server protocol 934). Three commits of the pull request
  (Kuenec) take the bitmap away from a host window of its own and keep `WM_PAINT` from
  the window procedure; the composition replaces their drawing into the surface, which
  left the picture of the parent under a translucent child at what it was at the first
  update. Measured against Windows 10 with a half transparent red child (`0x80800000`),
  `COLORREF` values read from the screen: a parent that turns from blue to green shows
  under the child with and without `WS_CLIPCHILDREN` (`007f80`; before `007f80` without
  and `7f0080` with it), a parent shown only after the child's first update as well
  (`7f0080`, before `000080`); six updates read like one; after a move through `pptDst`
  or `SetWindowPos()` the old place shows the parent; the kept half of a colour-keyed
  bitmap shows (before the bitmap was missing); the child stays in place when the
  top-level window moves (before it was gone); it is drawn over a sibling above it in the
  Z order, and a child of its own does not show. The window procedure gets no `WM_PAINT`
  and a 50 ms timer fires 20 times in one second (Windows 15). All of these read the same
  on Windows. A window that presents through a client surface (OpenGL, Vulkan) draws past
  the window surface: the bitmaps of the layered windows above it are blended over each of
  its frames, put together in a pixmap and sent in one blit, and when such a layered window
  changes its bitmap, place or visibility the last frame is presented again. Measured
  against Windows 10 with an OpenGL window that presents green, then blue, under a layered
  child (or a layered sibling above it) of half transparent red, fully transparent and
  opaque white parts: the 32 screen pixels read the same as on Windows (`007f80`, then
  `7f0080`; the transparent part shows the frame; after the layered window is hidden the
  last frame shows although the GL window does not present again). iZotope Aurora 1.2.0
  draws its editor through OpenGL and its dialogs (trial mode, usage data, options) and
  its Presets popup into layered children of the GL window: with the bitmap composed only
  at the surface flush the editor stayed on its first frame, the dialogs never showed and
  every click went to the invisible dialog; with the layered children clipped out of the
  GL window the editor under the Presets popup was black. Now the editor shows dimmed
  under the dialogs and under the popup as drawn. Blended over the window after the frame,
  the popup was missing from 40 single frames of a 30 s capture at 60 fps while the mouse
  moved over it; put together in the pixmap it is in all 1800 frames of two 30 s captures
  without mouse movement, and under the mouse it no longer blinks (observed at the screen,
  not captured). Below a top-level window of another process (a plug-in editor in the
  window of its host) the process of the child cannot reach the surface. It drew the
  bitmap through the window DC there: a second half transparent update blended over the
  first, and the picture stayed when the process ended without destroying the window. The
  bitmap is now in a section that the server hands to the process that owns the top-level
  window (server protocol 935); that process is told when the bitmap, the place or the
  visibility of the child changes and when the child is gone, and composes the bitmap as
  it does for its own children; a window of the child's process that presents through a
  client surface blends it over its frames. Measured against Windows 10 with a host and a
  client process (`projects/layered-foreign-670` in the workspace, 32 result lines, 30 of
  them screen pixels, two Windows runs the same): 18 lines differed before, 2 differ now,
  in 3 of 3 runs. A half transparent red child of the host's blue top-level window reads `7f0080`
  after an opaque update (before `0000ff`) and `007f80` when the host repaints green
  (`0000ff`), and the place shows the parent when the client ends without
  `DestroyWindow()` (before the picture of the child); below a child window of the host
  it reads `7f7fff`, then `007f80` (before `3f3fff`, `1f1fff`); below an OpenGL window of
  the client it follows the frames (`7f0080` over blue, before `007f80`) and the frame
  shows after it is hidden (before `003fc0`); moved with `SetParent()` into the host's
  window and back it shows in both (before it was missing after the way back). Two
  differences remain: a layered child that paints itself and never calls
  `UpdateLayeredWindow()` shows (Windows shows nothing), and a layered child inside a GDI
  window of its own process below a top-level window of another process is still drawn
  through the window DC, since the output of that window goes straight to the drawable
  and nothing holds it (a second half transparent update reads `0000ff` there, Windows
  `7f7fff`). The DC of the parent does not return the bitmap, as on Windows.
  `user32:msg` reports the same 28 lines before and after, `user32:win` no line it did not
  report before; REAPER 7.78 starts, paints and quits as before
- **win32u**: a mouse capture taken without a menu or move/size loop ends with
  `WM_CANCELMODE` when the window manager moves, resizes or changes the state of a window
  of that thread, unless a mouse button is held. The press on the window manager frame
  never reaches Wine; on Windows it would go to the capture window as a client click. WPF
  menus (SynthEdit 1.5) take the mouse that way, so an open menu stayed open and stayed
  behind at its old screen position while the window was dragged away. Win32 drop-down
  lists lose their capture the same way but have no handler for it, so they still stay
  until the next click. WineHQ bug 12027.
- **win32u**: `TrackPopupMenu()` keeps the mouse capture on the owner window, as Windows
  does, instead of moving it to the menu window, and a popup menu that does not track the
  right button (no `TPM_RIGHTBUTTON`) no longer swallows that button. Its `WM_RBUTTONUP`
  goes to the owner in screen coordinates, where `DefWindowProc` turns it into
  `WM_CONTEXTMENU`, and a right click outside the menu ends it and stays in the queue like
  a left click; neither happens while the left button is held for the menu. During the
  menu `GetCapture()` and `GUITHREADINFO.hwndMenuOwner` name the owner, the owner gets
  `WM_CAPTURECHANGED` when the menu ends, and a second `TrackPopupMenu()` from one of its
  handlers fails with `ERROR_POPUP_ALREADY_ACTIVE` unless it passes `TPM_RECURSE`. An
  application that opens a context menu from `WM_RBUTTONDOWN` and finishes the press in
  `WM_RBUTTONUP`, `WM_CONTEXTMENU` or `WM_CAPTURECHANGED` never saw those messages; Groove
  Agent SE opens its menus with an invisible `SMTG MessageOnlyWindow` as the owner. The
  pointer grab of the X11 driver stays on the menu window, since the owner need not be
  mapped. Measured against Windows 10 19045 with a self-driving probe: the eleven gestures
  of the first reference run now give the same messages. The new `test_menu_owner_input`
  passes, and the two capture checks in the user32 message tests that were marked todo now
  pass as well. Still different: the middle button, which Windows passes to the owner
  during a menu, and `WM_MENURBUTTONUP`, which Wine does not send.
- **winex11 / win32u / wineserver**: the driver reports the pointer on the frame the window
  manager draws around a window (`LeaveNotify`), as the non-client area of that window.
  Without a report the position the server holds stays where the pointer was last seen inside
  the window, and the `WM_MOUSEMOVE` the server synthesizes after every window move falls on
  a different part of the window after each step of a window manager drag: in SynthEdit 1.5,
  and in vatSys under KWin on Wayland, the menu bar items lit up one after another while the
  window was dragged by its title bar. The visible rectangle of a window does not contain the
  frame, so a plain position there went to the window behind: the pointer on the title bar of
  a sub-window activated the main window if that takes the focus on mouse moves. The driver
  now names the window, win32u runs `WM_NCHITTEST` for it, and the server keeps the position
  with that window while it is moved (`is_point_on_host_frame()`), so the window gets
  `WM_NCMOUSEMOVE` with `HTCAPTION`, as on Windows.
- **winex11**: on Xwayland the pointer is taken to be on the frame only when no X window has
  it. Xwayland does not see the pointer once it is on a surface that is no X window, the
  frames a Wayland compositor draws included; it then puts it on the root window, at the
  point where it was last seen inside the window. With a real mouse it does the same for an
  instant on every crossing from one X window to another, and the driver used to take that
  for the title bar as well: it sent a position just outside the window, the window behind
  got it, and a drop-down closed under the pointer (vatSys, giang17/wine issue 44).
  `XQueryPointer()` tells the two apart; a window that really was entered reports the pointer
  itself. Enter and leave events at the point where Xwayland lost the pointer are ignored for
  other windows, which come under it when the window is moved away, and `GetCursorPos()`
  returns the place outside, so `WM_MOUSELEAVE` still arrives. Measured with
  `projects/stale-leave-739` (a window that takes the focus on mouse moves, an owned window
  over it, a popup that closes when that is deactivated; relative pointer motions as from a
  mouse), before and after: popups closed under the pointer, KWin 6.8.4 with Xwayland
  24.1.15 17 of 60 and 0 of 60, KWin 5.27.11 with Xwayland 23.2.6 1 of 60 and 0 of 60; mouse
  moves the main window got during a title bar drag of 159 steps, 159 and 0, 96 and 0, and
  126 and 0 with KWin 5.27.11 on X11. vatSys itself under KWin 6.8.4, position menu of the
  Ground window: 1 of 40 and 0 of 80. The user32 `input`, `msg` and `win` tests have no new
  failure, and `input` gets 12 spurious `WM_INPUT` messages less.
- **winex11**: while the window manager moves a window on `_NET_WM_MOVERESIZE` (a title bar
  the application reports as `HTCAPTION`), the driver holds the capture on that window and
  the loop waiting for the end of the move no longer passes it mouse messages — what the move
  loop of win32u does, and Windows. The window manager has the pointer grabbed for the whole
  drag, so the position the server holds stays where the drag started, and the
  `WM_MOUSEMOVE` the server synthesizes after every step of the move went to whatever window
  the moved window had under that point; the `LeaveNotify` report above never comes when the
  drag starts inside our own window. Power BI Desktop 2.158 draws its title bar in WebView2:
  its six title bar buttons lit up one after another while the window was dragged, the
  frozen point wandering across 331–1493 px of the window's width in one capture; with the
  capture on the moved window in 405 of 412 samples of a drag, none lit up. A plain capture:
  with `GUI_INMOVESIZE` the driver would grab the pointer the window manager holds.
- **winex11**: a window manager move ends when the button is released, also while the thread
  always has a message to dispatch. The loop that waits for the end of the move
  (`move_resize_window()`) looked at the pointer only once the message queue was empty. A
  window that is invalidated again before its `WM_PAINT` returns never lets it run empty, nor
  does a timer whose handler takes longer than its interval: the thread stayed inside
  `SC_MOVE`, mouse clicks went nowhere, and a press on the caption of another window started
  the next `SC_MOVE` inside the first one. This matches the stacks of a vatSys that stopped
  responding with live traffic (giang17/wine issue 43); in vatSys itself it is not reproduced.
  The loop now returns to the pointer after 100 ms of messages. Measured with a window that
  is invalidated every 10 ms (`projects/move-loop-busy-43`, KWin 6.8.4, Xwayland 24.1.15): with
  a `WM_PAINT` of 30 ms the move did not end within 4 s, with unmodified Wine 11.0 either, and
  ends 144–249 ms after the release now; with one of 400 ms, 423–778 ms after it; without load
  5–17 ms, as before. The move loop of win32u, used without a window manager, gets the release
  as a message and was not affected (issue 740).
- **winex11 / win32u**: at scaled DPI the geometry a window manager chooses is not sent back to
  it rounded. Win32 coordinates cannot express every pixel row at a scale of 1.5, so the visible
  rect of a window the window manager has placed comes back up to two pixels off, and it was
  requested like a wish of the application. KWin insists on the geometry of a maximised window
  and confirms its own again: an exchange without an end, invisible to the application, whose
  win32 rect does not change, but a `SetWindowPos()` and a caption repaint per round on its UI
  thread (vatSys at 144 DPI, giang17/wine issue 45). While KWin moves a window it does not
  answer requests; the one sent at the end of a title bar drag stayed pending, all later changes
  waited for it, and the X window stood still from then on, also when the application moved or
  maximised the window. winex11 now remembers the geometry it passed on and the rect it became,
  and neither requests that rect nor reports it as a change again. A rect that differs from it by
  a single pixel is a request as before. The exchange also cost clicks, on this branch only: each
  round cancels a plain mouse capture, and one between the arrival of a button release and the
  moment the thread read it took the capture from the pressed button. win32u now keeps the
  capture until the thread has read the release. Measured with
  `projects/maximized-dpi-fight-45` (KWin 6.7.5, Xwayland 24.1.14, 144 DPI, client area of the
  maximised window at row 31), `ConfigureNotify` per second with the pointer moving and clicks
  that arrive: this branch 10042 and 18 of 60 before, 0 and 60 of 60 now, 60 of 60 also with the
  win32u part alone; unmodified Wine 11.0 3808, 12.0-rc2 80, 60 of 60 clicks each. After a title
  bar drag, five steps of one unit by the application, maximising and restoring all reach the X
  window; with unmodified 11.0 and 12.0-rc2 none does. Nothing changes at 96 DPI (issue 742).
- **winex11**: the window manager is offered no close function (`MWM_FUNC_CLOSE`) while the
  window's `SC_CLOSE` is grayed, disabled or missing in its system menu or the class carries
  `CS_NOCLOSE`. That is the test `WM_DELETE_WINDOW` is already discarded under, and the
  state the caption close button is drawn grayed in on Windows; the hints offered the
  function for every enabled window, so KWin drew an active close button whose click went
  nowhere. Qt 6 grays `SC_CLOSE` for a window created without `Qt::WindowCloseButtonHint`:
  the preferences and view options dialogs of Dorico 6 could not be closed from the title
  bar, while `Esc` and the dialog's own button worked. The button is now drawn disabled.
- **winex11**: a tool window (`WS_EX_TOOLWINDOW`) with a full caption gets its frame from
  the window manager like any other titled window. Since 2007 Wine has left every tool
  window undecorated and drawn the caption itself, so REAPER's floating FX chain windows,
  captioned `WS_EX_TOOLWINDOW` popups, showed Wine's own title bar inside the
  desktop theme. Tool windows without a caption (menus, tooltips, shadows) and windows
  that draw their own non-client area stay undecorated, and the window keeps its Windows
  geometry: the smaller tool window caption is what the window manager's frame replaces.
  Checked in REAPER, Cubase and Ableton Live 12; FL Studio and Fender Studio Pro 8 draw
  their own frame and are unchanged. Setting `DecorateToolWindows` to `N` under
  `HKCU\Software\Wine\X11 Driver`, or per application under
  `HKCU\Software\Wine\AppDefaults\<app.exe>\X11 Driver`, restores the previous behaviour.
- **winex11**: an ownerless layered popup that never takes the focus (`WS_EX_NOACTIVATE`) and is
  neither click-through (`WS_EX_TRANSPARENT`) nor topmost is managed by the window manager. Codejock
  Xtreme Toolkit Pro draws the drop shadow of its frames into such a window (`XTPFrameShadow`,
  style `0x94000000`, ex style `0x08080080`, WineHQ bug 60187); `is_window_managed()` mapped it
  override-redirect, so the shadow stayed above every other window and on every virtual desktop,
  where on Windows it is an ordinary top-level window. The bug's proposed test leaves out
  `WS_EX_NOACTIVATE` and `WS_EX_TOPMOST` and would also catch the four shadow windows JUCE 8
  creates around every popup menu and tooltip (ex style `0x00080088`, no `WS_EX_TRANSPARENT`).
  Measured on Xvfb with kwin_x11 with a reproducer carrying the Codejock styles
  (`shadow524.c`): override-redirect before, managed after with
  `_NET_WM_DESKTOP` and skip-taskbar states, below a foreign window that is activated; topmost,
  click-through, owned and non-`WS_EX_NOACTIVATE` variants and the JUCE 8 menu shadows stay
  override-redirect. SynthEdit's menus, REAPER with a JUCE 8 plugin editor and FL Studio reach the
  new branch zero times.
- **win32u**: a captioned window whose client area reaches into the caption or the borders
  — an application that draws its own title bar from `WM_NCCALCSIZE` — is shown with its
  full window rectangle and without a window manager frame (upstream `6cfa941df3f`,
  Wine 11.20, cherry-picked with its origin; Wine bugs 59877 and 42877). Before, the frame
  was derived from the standard caption and covered the top of the application's own title
  bar: a test window that keeps its borders and drops only the caption got decorations
  `0x7a` and an X window starting 23 px below its client origin; it now gets decorations
  `0x0` and the whole window. The main windows of FL Studio 2026 (no
  `WS_CAPTION`), Ableton Live 12 and Cubase 15 (client area inside the frame) keep their
  frame and geometry unchanged.
- **win32u**: a captioned window whose client top is not where `DefWindowProc`'s
  `WM_NCCALCSIZE` put it, or whose client `DefWindowProc` never computed, is shown with its
  full window rectangle and without a window manager frame as well (vatSys ASD window lost
  its title bar when maximised, giang17/wine issue 26, issue 534). `DefWindowProc` records
  the insets it returns from `WM_NCCALCSIZE` in the window, and the visible rect
  computation compares the client top with that record. Before, the ASD window that
  `Windows > Air` opens (`WS_OVERLAPPEDWINDOW`, its own 26 px title strip from
  `WM_NCCALCSIZE`) was undecorated while restored, because its client reaches into the
  frame; maximised by its own button, the application insets the client by 4/30/4/6, the
  client lay inside the standard frame, the visible rect shrank to it, the decorations
  flipped to `0x7a`, KWin put its title bar over the strip and moved the window down, and
  the application's next `WM_NCCALCSIZE` flipped the hints back with the strip outside
  the window. Now the decorations stay `0x0` through maximise and restore, the maximised
  window is the work area ((0,0)-(1920,1080), client (0,26)-(1920,1078)) and the strip
  stays on screen. A test window with a 30 px strip of its own
  (`projects/nc-titlebar-test/ncfull.c`) behaves the same at 96 and 120 DPI and in a
  prefix whose `CaptionHeight` makes the standard inset 30 px too, which a comparison
  against the standard metrics could not tell apart. Nine standard non-client layouts
  (plain, client edge, scroll bars, tool window, dialog frame, menu bar, a handler that
  takes `DefWindowProc`'s answer unchanged, one that adds a band at the bottom) keep
  `0x7a` and `0x1a` (`stdwin.c`). Unchanged, measured by the `_MOTIF_WM_HINTS` of every
  mapped window and a `+win` trace: Pianoteq 9, REAPER 7 and its FX window, Ableton Live
  12 Intro, Nuendo 15 (project window, MixConsole, VST MultiPanner), Power BI Desktop and
  the NinjaTrader 8 log-in window (both undecorated before), and vatSys's main window and
  tool windows. The window manager places the maximised undecorated window on the work
  area, so an application frame that `WM_NCCALCSIZE` keeps at the edge is on screen there
  (4 px for `ncfull.c`), where Windows keeps it off screen.
- **dwmapi / win32u**: the sizing border that a window with its own title bar keeps is
  drawn dark when the application asked for a dark frame.
  `DwmSetWindowAttribute( DWMWA_USE_IMMERSIVE_DARK_MODE )` (also the value 19 of older
  Windows 10 builds) was a stub; it now records the request at the window, and `nc_paint()`
  fills what is left of the frame of a captioned window whose client starts above the
  caption with the colour of a dark title bar (`#202020`) instead of the light 3D frame.
  Softube Central 3.1.0 (Electron) drops its caption in `WM_NCCALCSIZE` and keeps a 4 px
  sizing border on the left, right and bottom; the window has no window manager frame
  (see the two entries above), so that border was Wine's classic frame and stood out on
  three sides of a dark window (`D4D0C8 FFFFFF D4D0C8 D4D0C8` from the left edge), with
  nothing at the top. Chromium takes the request from the Windows app theme: with
  `AppsUseLightTheme` = 0 under `HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize`
  Softube Central sets the attribute to 1 and its border is `202020` on all three sides;
  in a prefix without that value it sets 0 and the border is as before. A test window of
  that kind (`ncdark.c`): light frame without the attribute, `202020` with it, the light
  frame again after TRUE and then FALSE; a standard captioned window that sets the
  attribute keeps its window manager frame (decorations `0x7a`) (issue 786)
- **winex11**: dragging the caption of a maximised window restores it under the pointer
  and moves it (vatSys ASD title strip, giang17/wine issue 26, issue 547). The driver
  refused `SC_MOVE` for every maximised window and `DefWindowProc`'s own move loop returns
  at once for one, so `WM_NCLBUTTONDOWN` on `HTCAPTION` did nothing; a window with a
  window manager frame never showed it, because there the frame takes the drag. A move
  started with the mouse is now passed to the window manager (`_NET_WM_MOVERESIZE`) for a
  maximised window too; sizing and the keyboard move stay refused. A test window with a
  30 px strip of its own that answers `HTCAPTION` (`projects/nc-titlebar-test/capdrag.c`,
  KWin 5.27.11 on X11): before, the window stayed at (0,0)-(1920,1080) through press, ten
  pointer steps and release; now KWin restores it after the third step to 800x500 with
  the pointer at the same three quarters of the strip width, the window follows the
  pointer, and the application sees `WM_ENTERSIZEMOVE`, `SC_RESTORE`, the moves and
  `WM_EXITSIZEMOVE`. A press and release without a move leaves the window maximised; the
  drag of the restored window is unchanged. The maximised vatSys ASD window (1920x1080)
  is restored to 804x478 under the pointer and moved the same way.
- **win32u**: the menu bar is laid out again when its window gets or loses `WS_CAPTION`
  (giang17/wine issue 31). The items of a bar are measured through
  `WM_UAHMEASUREMENUITEM` only for a captioned window, and the layout was kept until the
  items or the width changed, so a window that dropped `WS_CAPTION` at the same width kept
  the height its owner had answered. Ableton Live 12 makes its bar 4 px taller that way
  and goes fullscreen by removing `WS_CAPTION` and `WS_THICKFRAME` and placing the window
  19 px above the monitor; from a maximised window the bar keeps its width, the client
  area started 4 px below the monitor's top, Live took 4 px off the window height again
  and again, and the fullscreen request was dropped. Measured with
  `projects/menubar-uah-caption-test/uahcaption.exe`: the bar is 18 px instead of 22 after
  the styles are dropped at the same width. Live 12.4.5, KWin 5.27 on X11, F11 from the
  maximised window: `_NET_WM_STATE_FULLSCREEN` at 1920x1080, before no fullscreen state.
  Since the backport of upstream's `b94b54c62b7` (Wine 11.22) the bar is laid out at every
  `get_menu_bar_height()` call, which covers this case without a condition of its own; the
  test window and Live give the same result.
- **win32u / user32**: a visible top-level window that loses both `WS_CAPTION` and
  `WS_THICKFRAME` through `SetWindowLong()`, or gets one of them again, is posted
  `WM_DWMNCRENDERINGCHANGED` (wParam: has a frame), and when the message is dispatched its
  frame is computed again (`SetWindowPos()` with `SWP_FRAMECHANGED`, no size, move,
  Z-order or activation), as on Windows 10, where that also happens when the window
  procedure does not pass the message to `DefWindowProc` (giang17/wine issue 31).
  Ableton Live 12 relies on it on the way back from fullscreen to a maximised window: it
  sets the two styles again and calls `SetWindowPlacement()` with `SW_SHOWMAXIMIZED`,
  which does nothing for a window that is maximised already, so the client area stayed
  where the uncaptioned window had it and the window came back undecorated at the size of
  the monitor. Measured on Windows 10 22H2 and here with
  `projects/maxstyle-roundtrip-test/maxstyle.exe` (the sequence of Live on a maximised
  window with a menu bar, the three variants `SetWindowPlacement()`, `ShowWindow()` and no
  call; which style changes post the message): after the message loop the client area is
  that of the maximised window again on both. Live 12.4.5, KWin 5.27 on X11, F11 twice
  from the maximised window: fullscreen, then maximised with its frame at 1920x1045+0+35.
  Not done: Windows also posts the message when a window is first shown, and it does not
  compute the frame for a `WS_POPUP` window that got a caption.
- **winex11**: with several monitors, each side of `_NET_WORKAREA` is applied to the
  monitor whose edge is nearest to it instead of to every monitor (giang17/wine issue 26,
  issue 546). `_NET_WORKAREA` is one rectangle for the whole X screen; KWin sets only that
  and not `_GTK_WORKAREAS_D0`, and `get_work_area()` intersected it with each monitor, so
  a panel at the bottom of a low monitor cut the work area of a taller monitor beside it
  at the same height. A window the application maximises (`ShowWindow(SW_MAXIMIZE)`, a
  maximise button it draws itself) is sized from `rcWork`, so it first stopped there and
  reached the monitor's bottom only when the window manager placed it. A side of the
  rectangle that lies inside several monitors now belongs to the monitor that a panel
  explains with the least thickness; monitors at the same distance are all cut as
  before, a single monitor and a window manager with `_GTK_WORKAREAS_D0` are unchanged.
  The panels' `_NET_WM_STRUT_PARTIAL` cannot give the answer: Plasma 5.27 on X11 sets a
  strut of zeros for a panel whose edge is not the edge of the X screen, and under a
  Wayland session the panels are no X windows. Measured with
  `projects/workarea-546/workarea.exe` (`GetMonitorInfo`, window rectangle after
  `SW_MAXIMIZE`) on Xwayland with two outputs of 1024x600 and 1024x800 side by side and
  `_NET_WORKAREA` set by hand: for `0,0,2048,560` the second monitor's work area ends at
  800 instead of 560 and the maximised window at 804 instead of 564, the first monitor
  keeps 560; a panel at the bottom or right of the second monitor, at the left of the
  first and at the top of both give the expected work areas; one monitor with a 44 px
  panel keeps 1036. A monitor with a panel of its own that another monitor's panel hides
  in the single rectangle gets its whole area.
- **win32u / winex11**: a top-level window the window manager raised on its own (a click
  under X11) is brought to the top of the win32 Z-order as well, as Windows does on
  activation, and the win32 order that results is applied back to the X stacking. An
  application may keep another of its windows above the activated one from
  `WM_WINDOWPOSCHANGING` — Cubase 15 implements *Always on Top* for its tool windows that
  way (the Audio Performance monitor carries neither `WS_EX_TOPMOST` nor an owner) — and
  Wine then saw no Z-order change at all: `set_active_window` never touched the Z-order,
  so the project window already sat below the monitor in win32 terms while KWin had just
  raised it over the monitor. `winex11` had no way to express a sibling-relative order
  either: `XConfigureWindow` with `CWSibling` is refused with `BadMatch` under a
  reparenting window manager, and a pure raise is dropped for managed windows (upstream
  `69e3a51b3dc`). The driver now sends the EWMH `_NET_RESTACK_WINDOW` message for a
  window the win32 order puts below a visible sibling, on every Z-order change and, flagged
  by win32u, after a window-manager raise; a change of `_NET_CLIENT_LIST_STACKING` is
  checked for the active window too, since a click on the frame never reaches Wine.
  Verified with Cubase's monitor against clicks into the inactive and the active project
  window, the monitor and the KWin title bar (12/12 keep the monitor above); the user32
  window tests are unchanged. With the project window in KWin fullscreen that was not
  enough: KWin stacks the active fullscreen window in a layer of its own, which no
  `_NET_RESTACK_WINDOW` request crosses. While the win32 order keeps an ownerless, visible
  tool window of the same process directly above a managed window, `winex11` therefore also
  makes it transient for that window (`WM_TRANSIENT_FOR`), which KWin carries into the
  fullscreen layer, and drops the hint again when the order changes or the window is hidden
  or destroyed; a tool window has no taskbar entry to lose, and KWin minimises it together
  with its main window. Measured with `scripts/repro-432-fullscreen-ontop.sh` (workspace) on
  KWin X11: above the active fullscreen main window in 0 of 4 steps before, 6 of 6 after;
  confirmed by the user in Cubase Pro 15.0.30. Cubase hides the monitor itself while another
  application is active and shows it again on the next click into a Cubase window. On a
  single monitor, with a fullscreen window that is not maximized as well (Wine clips the
  cursor only to such a window, `clip_fullscreen_window()` skips maximized windows with a
  caption; Cubase's project window maximized and then put in fullscreen is not clipped), a
  tool window kept above stayed visible but could not be clicked: the Expose rectangles
  of a window growing to fullscreen include the area beneath the tool window, and
  `X11DRV_Expose()` passed them to `update_window_zorder`, which moved the fullscreen window
  above the tool window in the win32 order while X kept the opposite. With the cursor
  clipped to the fullscreen window (its monitor is the whole virtual screen), every click
  arrives at the clip window and win32 hit-testing picks the target, so the clicks went to
  the fullscreen window. An Expose beneath the window's transient tool window no longer
  changes the win32 order (same repro on one 1920x1080 screen: 0 of 3 clicks reach the
  tool window before, 3 of 3 after; issue 570).
- **win32u / winex11**: the Z-order resync after a window-manager raise no longer counts a
  window's own owned popups as predecessors. `sync_zorder_after_wm_raise()` looked for the
  first visible window above the clicked top-level and, if there was one, requested
  `HWND_TOP` with `SWP_WINE_ZORDER_SYNC`; an owned popup above its owner is the normal
  win32 order (`swp_owner_popups()` puts it back there on every Z-order change of the
  owner), so the request changed nothing in win32 and still made the driver send
  `_NET_RESTACK_WINDOW(Below, popup)` to the window manager — on every click, as long as one
  visible owned popup sat above the main window. vatSys (giang17/wine issue 21, 32-bit
  WinForms, the map drawn with Direct2D) flickered on nearly every map click once one of its
  owned forms (Jurisdiction, Error Window, the OzStrips form) had ended up above the main
  window; in the clean launches all of them sat below it. The window manager keeps owned
  windows above their owner anyway (`WM_TRANSIENT_FOR`, set by winex11 for owned windows).
  The predecessor walk in win32u and the two in winex11 (`sync_window_position()` for the
  sibling of a managed window, `net_client_list_stacking_notify()`) now skip windows owned by
  the window, directly or through the owner chain; an unmanaged window still counts them for
  "top", since it must not be raised over its own popups, and ownerless predecessors keep the
  behaviour of the entry above. Measured with `scripts/repro-517-owned-popup-resync.c` (main
  window with a child, 8 clicks into the child on `:99` with kwin_x11): one owned popup above
  the main window — resync and `_NET_RESTACK_WINDOW` on 8 of 8 clicks before, 0 of 8 after,
  the popup stays above in `_NET_CLIENT_LIST_STACKING`; the Cubase pattern (ownerless tool
  window held above from `WM_WINDOWPOSCHANGING`) — 8 resyncs, 15 restack requests and the
  tool window above after every click, before and after alike; with both windows the restack
  now names the tool window instead of the popup. The reporter's build with the equivalent
  win32u change: 0 resyncs in 26 map clicks against 9 of 13 before, no flicker. user32 `win`
  tests: the same five failures before and after.
  A click into a child of the active window (the map, not the main window itself) went
  through the `WM_MOUSEACTIVATE` branch of `process_mouse_message()` and resynced as an
  activation, i.e. with `SetWindowPos(HWND_TOP)`, although the window was active before the
  click and Windows leaves the Z-order alone. Once owned `WS_EX_APPWINDOW` windows counted as
  predecessors (group transients, entry below), every plain map click in vatSys moved the main
  window to the top, `swp_owner_popups()` lifted the owned windows back above it, and the map
  was erased and repainted in full — the map flicker the reporter still saw on Plasma 6.7.5
  under XWayland with no change of the X stacking (giang17/wine issue 29). Such a click now
  takes the path of a click into the window itself and only re-applies the win32 place.
  Measured with `projects/appwindow-taskbar-test/childclick.c` (main window with a child map,
  two owned `WS_EX_APPWINDOW` windows over it, five clicks into the map on `:99` with
  kwin_x11): `WM_WINDOWPOSCHANGING` to the main window, `WM_ERASEBKGND` and full-size
  `WM_PAINT` to the map 5/5/5 before, 0/0/0 after, also with the map focusing itself on
  `WM_MOUSEMOVE` as vatSys does — the same messages as Windows 10 19045 in the reference VM
  (`selfclick`: `WM_MOUSEACTIVATE` to the map and the main window, `WM_LBUTTONDOWN`, no
  Z-order or paint message); vatSys map clicks resync as "already active" (3 of 3); the
  Cubase pattern of `repro-517` (`tool`, `both`) keeps the tool window above after 8 of 8
  clicks. user32 `msg` tests: identical failure lines; `win`: no new failure.
  The re-application itself no longer touches the win32 Z-order either: it passed the nearest
  *visible* predecessor as insert-after, and with windows that are never shown between that
  predecessor and the main window (vatSys owns several, between its ATIS window and the main
  window) the call moved the main window above them, ran `swp_owner_popups()` and invalidated
  the whole window on every map click — the full map repaint the reporter still measured on
  Plasma 6.7.5 after the change above, found and analysed by the reporter. It now passes
  `SWP_NOZORDER`; the driver works the X sibling out of the win32 order anyway. `childclick.c`
  with three never-shown owned windows (`hidden`): `WM_WINDOWPOSCHANGED`, `WM_ERASEBKGND` and
  full `WM_PAINT` 5/5/5 before, 0/0/0 after, one restack request per click before and after;
  Windows 10 19045 sends none of them with the same Z-order. vatSys map clicks: no
  `swp_owner_popups()`, no post-move invalidation; `repro-517` keeps the owned and the tool
  window above after 8 of 8 clicks.
- **winex11**: a click into the main window no longer drops it behind windows of other
  applications. The resync of the entries above asked the window manager to put the raised
  window *below* its win32 predecessor (`_NET_RESTACK_WINDOW`, `Below`). KWin applies that to
  an internal order in which the predecessor still has the place where it was last raised
  itself, whatever is shown because of a transient relation, so the main window landed there,
  behind everything that had come to the front since (vatSys with its VSCS window open and a
  terminal behind it, giang17/wine issue 41; not limited to Wayland). `raise_predecessors()` raises
  the windows of the same process that win32 has above the active window instead, only when
  `_NET_CLIENT_LIST_STACKING` shows one of them below it, only once X and win32 agree on the
  active window, and once per user input. Windows that are transient for the main window —
  owned ones, and the tool window directly above it from the fullscreen case — need no
  request at all. A raise without a sibling is used because KWin 5.27 drops a window to the
  bottom when it is asked to put it above the window it is directly above already. A Z-order
  the application sets between its other windows keeps the `Below` request. Measured on `:99`
  with kwin_x11 5.27.11 and a window of another application over the main window
  (`projects/appwindow-taskbar-test`): two owned `WS_EX_APPWINDOW` windows (`run-foreign.sh`) — the
  clicked main window behind the foreign window after 5 of 5 clicks before, in front after 5
  of 5 now, as with unmodified Wine, and no request instead of one per click; two main windows
  and two tool windows the application keeps above them (`run-twomains.sh`, the Cubase
  pattern) — wrong after 9 of 9 clicks before, right after 9 of 9 now. `repro-517`,
  `repro-432` with and without fullscreen, `childclick` and `latemain` keep their order; user32
  `win` and `msg` tests without a new failure. vatSys on a desktop with two monitors: five
  clicks into the map of the active main window put it behind the foreign window before, none
  of them does now; Cubase 15 keeps its Audio Performance monitor above the project window
  and the MixConsole (issue 736)
- **winex11**: a window no longer drops behind the main window of its application when it is raised
  while a menu is open. In the standalone applications of KORG M1 Le and MS-20 (JUCE 5.4.7) a
  click into a combo box of the *Audio Settings* window put that window behind the main window,
  and only the drop-down list stayed visible. JUCE raises the window with
  `SetWindowPos(HWND_TOP)` while it shows the topmost list and its four shadow windows, and
  the driver passed the resulting place on as `_NET_RESTACK_WINDOW`, `Below` a shadow window.
  The window manager does not manage that window (override-redirect); KWin does not find it among
  its clients and lowers the window behind the others of the application instead
  (`X11Window::restackWindow()`, kwin 5.27 and 6.7). `get_visible_predecessor()` in winex11 now
  passes over windows the window manager does not manage, also those of another process, and
  nothing is requested when no other window is above. Measured on `:99` with kwin_x11 5.27.11:
  the window in front after 0 of 4 clicks before and 4 of 4 now, with the popup in the same and
  in another process (`projects/popup-restack-816` in the workspace); M1 Le and MS-20 keep *Audio Settings*
  in front with each of its four combo boxes open (issue 816)
- **winex11**: an owned popup that is an ordinary application window — neither topmost nor a
  tool window, not layered, click-through or `WS_EX_NOACTIVATE` — is managed by the window
  manager even when it is shown without activation. Before, such a popup without caption,
  frame, system menu or `WS_EX_APPWINDOW` was override-redirect, and KWin draws override-redirect
  windows in a layer above every managed window, whatever their X stacking order
  (`Workspace::updateXStackingOrder()`, kwin 5.27 and 6.7): Fender Studio Pro 8's save query on
  quit (`#32770`, `WS_EX_TOPMOST`) opened below its video player and plug-in windows
  (`CCLShadowWindowClass`, style `0x9e000000`, ex style `0`), and the application looked frozen
  until the video player was closed (issue 568). The styles of all top-level windows were
  recorded while Studio Pro 8, REAPER with a JUCE 8 plug-in, Ableton Live 12 and FL Studio were
  operated (`scripts/window-style-census.sh`): every menu, tooltip, drop-down list, drag image
  and framework popup carries at least one of these extended styles — Win32 menus and tooltips
  `WS_EX_TOPMOST`, JUCE menus and WebView2 popups `WS_EX_TOOLWINDOW`, Studio Pro's small CCL
  popups `WS_EX_LAYERED`, Live's popups `WS_EX_NOACTIVATE` — and stays override-redirect; FL
  Studio's browser, channel rack and settings windows match the rule and were managed in the
  recording already. Measured with `scripts/repro-568-unmanaged-stacking.sh` (an owned popup
  shown without activation, a topmost captioned window over it, then destroyed; `:99` with
  kwin_x11): the popup is managed and lies between the main window and the topmost window in
  `_NET_CLIENT_LIST_STACKING` in 3 of 3 runs, and above the main window once the topmost window
  is gone. In Studio Pro 8 the query shows above the video player and the plug-in window, and
  Studio Pro, REAPER, Live 12 and FL Studio worked with their menus, drop-downs and tooltips
  and quit cleanly (user check). user32 `win`, `input` and `msg` tests: no new failure (two
  mouse-input failures in `win` and eight hotkey failures in `msg` came and went between runs
  of the previous build as well). An earlier attempt that restacked the override-redirect
  windows below the frames in X changed nothing on screen under KWin and is reverted
  (`a8d19f0bb18`). Wine's own popup menus (class `#32768`) are excluded from the rule: they
  are created as owned `WS_POPUP` with ex style `0` and get `WS_EX_TOPMOST` only when shown,
  while `create_whole_window()` decides at creation — the census above saw them after they were
  shown. Managed, a click on a menu item let KWin activate the menu window, the owner lost the
  activation and the menu closed before the item was chosen: in REAPER on Plasma Wayland the
  menu bar and right-click menus opened, but no item could be clicked, while shortcuts worked
  (issue 629). With the class excluded, menu items work again in REAPER (user check, Plasma
  Wayland)
- **winex11**: a captionless popup with a system menu that is a tool window and is shown without
  activation is no longer managed by the window manager, unless it is layered, click-through and
  not topmost. JUCE up to 8.0.1 gives every window without a title bar `WS_POPUP | WS_SYSMENU`
  and shows it with `SW_SHOWNA`; its popup menus (ex style `0x80`, topmost only later) and the
  shadow strips around them were managed because of the system menu. With focus follows mouse
  KWin focused a menu as the pointer entered it and then the window the pointer left it for, and
  JUCE closes a menu once the focus is on a window that is not its own: a plug-in menu in a host
  frame closed as soon as the pointer moved over it and back. Measured with a JUCE 7.0.9 test app
  that embeds its editor in a plain Win32 frame (`:99`, kwin_x11, focus follows mouse): the menu
  stays open in 4 of 20 rounds before and 20 of 20 after; with click to focus, and without the
  frame, 20 of 20 before and after. The shadow strips JUCE keeps around a main window are tool
  windows with a system menu too (ex style `0x800a0`, layered, click-through, not topmost) and
  stay managed: Mosen333/wine `134d557f1c2` and `bf709f42fec` (Martin Osenkov), which this change
  follows, made them override-redirect as well, and Dexed's shadow strips then stayed on screen on
  another virtual desktop. The decision is taken when the window is created and on every
  `SetWindowPos()` before it is shown, so `WS_EX_TOPMOST` cannot tell a JUCE menu from a
  shadow; the shadows around a menu are decided again when their X window is created anew for
  per-pixel alpha, by then topmost. In a recorded working session (Cubase 15, FL Studio, REAPER,
  Studio Pro 8, Live 12 and five other applications, 240 windows) the only windows the rule
  changes are the menus and menu shadows of a JUCE plug-in in FL Studio; Cubase's Audio
  Performance monitor (issue 431) has no system menu (issue 769)
- **win32u**: the palette messages of an activation are sent only on a palettized display.
  `set_active_window()` sent `WM_QUERYNEWPALETTE` to every newly active window and, when the
  window answered, broadcast `WM_PALETTEISCHANGING`. Wine's own user32 message tests, which
  also run on Windows, never require the message: `dlls/user32/tests/msg.c` lists
  `WM_QUERYNEWPALETTE` 35 times, 33 times as `optional` and twice as `wine_only`, and two of the
  optional entries carry the note that the message should not be sent. Both messages serve the
  realization of a logical palette, which only a palettized display has. WinForms answers
  the message in `Control.WmQueryNewPalette` with `Invalidate(true)`, so under Wine every
  activation erased and repainted the whole window with its children. vatSys (giang17/wine
  issue 21) calls `SetFocus` on its map child on every `WM_MOUSEMOVE`; each time the pointer
  came back onto the map from a popup the main window was activated and the Direct2D map
  flickered. `is_palette_display()` now checks `RASTERCAPS` of the display DC once per process
  (winex11 reports `RC_PALETTE` only for a palettized visual) and both messages are skipped
  otherwise. Measured on a TrueColor display, 11 activations alternating between two windows:
  11 `WM_QUERYNEWPALETTE` before, 0 after. user32 `msg` tests: the same failure lines before
  and after; the `test_msg_setpos` steps that expect `WM_ACTIVATEAPP` where Wine sent
  `WM_QUERYNEWPALETTE` now pass inside their `todo_wine` blocks (9 steps).
- **win32u / winex11 / wineserver**: owned `WS_EX_APPWINDOW` windows get their own taskbar
  entry, and owned windows follow their owner as on Windows. vatSys (giang17/wine issue 29)
  owns its strip windows and VSCS and gives them `WS_EX_APPWINDOW`; on Windows each has a
  taskbar button, under KDE none had one, because winex11 set `WM_TRANSIENT_FOR` to the owner
  and task managers never list a transient window. winex11 now makes such windows transient
  for the root window — a group transient (NETWM 7.3) — with the owner as group leader: KWin
  keeps a group transient above every window of its group mapped before it, so the owner
  never comes above them, and task managers list it (Plasma 5 X11 model
  `xwindowtasksmodel.cpp:224` skips only transients for a known non-root window; the Plasma 6
  Wayland model takes KWin's parent window, which a group transient does not have). The first
  version of this change (issue 531) left the windows without any transient hint and had the
  driver restack the owner after every raise; under KWin on Wayland each of those corrections
  was a visible frame — the map click flicker of issue 517 came back — and an owner the
  application activated during a move of an owned window (vatSys focuses its map on
  `WM_MOUSEMOVE`) stayed above that window for good (giang17/wine issue 29, issue 538).
  Measured with `projects/appwindow-taskbar-test/run-538.sh` on kwin_x11: with the group
  transient the owned windows lie above the owner from the first map, and the driver's
  stacking corrections after clicks and activations of the owner drop from 13 to 0 for
  `tbtest` and from 11 to 0 for vatSys. Known cost of the group transient: KWin also keeps
  it above the owned windows mapped before it, so an older owned window cannot be raised
  above a younger one (vatSys VSCS, mapped before the strips, stays below them where they
  overlap; the order changes with the map order after a minimise and restore). Taking the
  owner's transient relation away in issue 531 also exposed where Wine's own owner Z-order
  differed from
  Windows 10 (measured with `projects/appwindow-taskbar-test/ownerz.c` in the reference VM):
  `SetWindowPos(owner, HWND_TOP)` and showing the owner now lift all its owned windows above
  it, also those below it because the owner was set with `GWLP_HWNDPARENT` after creation;
  `ShowWindow` minimising the owner sends `WM_SHOWWINDOW(SW_PARENTCLOSING)` to its owned
  windows and leaving the minimised state `SW_PARENTOPENING`, so they hide and come back with
  it; `SW_HIDE` keeps the Z-order place of a top-level window that is neither active nor an
  owner. On the X side the driver restacks such a window below its win32 predecessor after
  the map (KWin stacks a window mapped without activation below the active one) and the owner
  below it, and repeats the stacking check once the window manager confirms an activation;
  the server's expose heuristic no longer moves a window above a window it owns, nor above a
  same-owner `WS_EX_APPWINDOW` sibling. Measured: `ownerz` order, visibility and messages
  identical to Windows 10 under kwin_x11 (and under the null driver on the 11.20 experiment);
  vatSys with six taskbar entries, the strips and VSCS above the map after activation,
  minimise and restore. user32 tests on the 11.20 experiment with the same changes: `win` no
  new failure and five `todo_wine` checks succeeding, `msg` identical failure lines.
  Smoke-tested on the desktop with Ableton Live 12, the KM88 Editor, FL Studio 2026 and
  Cubase 15 (its tool windows are ownerless and unaffected).
  A group transient is related only to the group members the window manager managed before
  it (KWin `X11Window::checkGroup()`, the same in 5.27 and 6.7): an owned window shown before
  its owner — vatSys shows VSCS and ATIS behind its splash screen and the main window after
  it — stayed unrelated to the owner, and KWin raised the main window above those two on
  every click and activation while OzStrips, shown later, stayed above (giang17/wine issue
  29, issue 548). Such a window now takes the owner as `WM_HINTS` group leader only while
  the owner is visible, and showing or hiding the owner rebuilds the hints of the owned
  windows mapped before it, so KWin regroups them behind the owner and keeps them above it
  from then on. Measured with `latemain.c` (owner shown 2 s after two owned windows) on
  kwin_x11: the owner lies below them from the first snapshot and the driver's corrections
  over five click rounds drop from 8 to 0; vatSys's main window, shown after VSCS and the
  strip windows, is never above them after the start over map clicks and activations
  (`run-vatsys-clicks.sh`, `xprop -spy`), where before every click raised and lowered it.
  UTAU 0.4.19 has the same pattern with a 1x1 owner that skips the taskbar (KDE bug 514758):
  its project window now has `WM_TRANSIENT_FOR` set to the root window and its own taskbar
  entry, which stays while it is minimised (Plasma 5.27.12 on X11).
- **Owned windows after their owner is hidden and shown again (winex11)**: an owned window
  without `WS_EX_APPWINDOW` is transient for its owner (`WM_TRANSIENT_FOR`). When the owner
  was hidden and shown again KWin did not take the relation up again, although the property
  still named the owner's window, and raised the activated owner above the windows it owns —
  the same for a window owned by a dialog after the dialog was hidden and shown. Writing the
  property again with the same value changed nothing. The driver now removes
  `WM_TRANSIENT_FOR` from the mapped windows a window owns when it is hidden and rebuilds
  their hints when it is shown, as it does for the window group of owned `WS_EX_APPWINDOW`
  windows. Nothing changes for a window whose owner was never shown or is on another thread.
  Measured with `scripts/repro-508-owned-toplevels.sh --driver x11` from KWin's window list
  (KWin 5.27, Plasma Wayland session through Xwayland): 4 of 22 checks failed before, none
  now, also with the main window maximized; on kwin_x11 (stacking from
  `_NET_CLIENT_LIST_STACKING`) 2 of 9 before, none now (issue 588). A window that loses its
  owner at run time (`SetWindowLongPtr(GWLP_HWNDPARENT, 0)` and a frame change) no longer
  keeps `WM_TRANSIENT_FOR`: KWin listed the former owner as its parent, now none; the
  relation the driver itself gives an ownerless tool window is kept (issue 589)
- **winex11**: a window shown without activation no longer flashes in the taskbar. KWin marks
  every normal window it does not activate on map with `_NET_WM_STATE_DEMANDS_ATTENTION`;
  Windows flashes a taskbar button only on `FlashWindowEx()` or when another process keeps the
  foreground. The driver now removes the state once per map when the map did not ask for
  activation or the foreground belongs to the same process, unless `FlashWindowEx()` set it.
  vatSys's strip windows and VSCS came up flashing on every start.
- **winex11**: a window with an area that is mapped without activation keeps the hint not to
  focus it (`_NET_WM_USER_TIME` 0), as upstream sets it. The fork leaves the hint out so that FL
  Studio comes to the front when it starts, and it did so for every managed window with a caption
  and without an owner while another window of the process held the foreground. KWin then gave such a window
  the focus: a top-level window that a second thread showed with `SW_SHOWNOACTIVATE` took the
  foreground from the main window of the process, which keeps it on Windows 10 and in Wine 11.0
  and 12.0-rc2. The exception now covers only a window without an area, the 0x0
  `TApplication` window of a Delphi application, mapped while the main form holds the
  foreground. FL Studio 2026 comes to the front over a window that had the focus as before (on
  `:99` with kwin_x11), and without the exception it stays behind it. Of the 51 scenarios of
  `attach3` (calls in four threads against Windows 10) 32 are as on Windows, 27 before; the
  other 19 first differ in a `SetActiveWindow()` step. `msg.c:5690` of the user32 `msg` test, an
  overlapped window shown with `SWP_SHOWWINDOW`, failed in every run and passes now (issue 773)
- **winex11**: a full-screen popup of the application in the foreground that is shown without
  activation leaves the activation with the main window. `window_set_wm_state()` requested the
  activation for every full-screen window it mapped, whatever the application asked for, so a menu
  drawn in a window of the size of the screen deactivated its owner. A popup with an owner, or
  one with `WS_EX_TOOLWINDOW` or `WS_EX_NOACTIVATE`, is now left out while a window of its process
  holds the foreground; the ownerless full-screen window of a game is activated as before.
  Test program with nine cases on `:99` with kwin_x11 against Windows 10: the owner kept the
  activation in none of the five cases with such a popup before and in all five after, and the popup
  is on top; the two controls are unchanged, and the two ownerless cases still differ from Windows on
  purpose. user32 `win`, `input` and `msg` have no new failure. The report comes from
  dguedry/vstenv (Komplete Kontrol 2.9.6, menus closing at once), not reproduced with it:
  version 3.5.5 asks for the activation itself (issue 752)
- **win32u**: `GetGlyphOutline()` with a matrix that mirrors or turns the glyph no longer depends on the FreeType
  version (backport of upstream merge request 13024, Paul Gofman, not merged yet). A negative value of the matrix
  was passed on without its sign in the upper 32 bits, -1.0 became +65535.0. FreeType 2.13.2 ignores those bits,
  2.15.0 does not: with it 140 of 160 cases (`projects/glyph-outline-mirror-812`: eight matrices, five formats, two
  sizes) were wrong, black boxes up to 1.9 million pixels high and empty bitmaps, now none, as on Windows 10.
  WineHQ bug 61115 reports long spikes instead of text in Sure Cuts A Lot 6 Pro and Easy Cut Studio 6 (not
  checked here). `gdi32_test font`: 0 failures with both versions (issue 812)
- **win32u**: `GetTextMetrics()` no longer ends the process for a font whose size rounds down to 0
  pixels per em when it is created with a width of its own. The check for a too large width
  divided by the text height, which is 0 for Emmentaler-Brace, a music notation font with a cell 24 times
  as high as its em, at an `lfHeight` from 1 to 11. Windows 10 returns the height 0 too; height, ascent and
  descent are the same in 108 of 108 combinations of height and width. The comctl32 `status` test,
  which asks for every installed font in small sizes, ended there and passes now (issue 745)
- **win32u**: GDI text of an application that leaves the font height at 0 has the size it has on Windows. The
  default was a cell height of 16 pixels, on Windows it is an em height of 16: Segoe UI came out 16
  pixels high instead of 21, Arial 16 instead of 18, and a width given with it was ignored. Measured on Windows
  10 with ten outline font names, for which 0 gives the metrics of -16, with and without a scaled mapping mode. A
  height that is less than a pixel after scaling no longer selects that default: at a scale of
  1/10 text with a height from 1 to 9 was 16 pixels high, on Windows it is 2, now 1. Bitmap fonts are
  unchanged. gdi32 `font` and `mapping`, gdiplus `font` and `graphics` pass (found with issue 745)
- **win32u**: a process with a user interface starts in 16 ms instead of 57. Each one opened and parsed all
  fonts of the host and the prefix, about 1500 files here, and started fontconfig for it, 43 ms every
  time; it counts where an application starts many processes, such as an installer with a helper per
  file. Now one process records the font list in shared memory and the others take it over, after they
  have checked that the font directories, the fontconfig configuration, the registry keys, the locale and the
  environment are the same; otherwise the fonts are parsed as before. The font list is identical with and without
  it (trace of all faces, and 8918 lines of a program that enumerates every font), 17 kinds
  of changes to the fonts within a session are noticed, and gdi32 `font`, gdiplus `font` and dwrite `font`
  and `layout` give the same results in a new prefix. A font file that is overwritten in place, without a
  change to its directory, is noticed in the next session only. Nothing is stored on disk;
  `WINE_FONT_LIST_CACHE=0` turns it off (issue 696)
- **winex11, win32u**: a minimized window that is restored from the task bar is no longer minimized
  again when the application calls `SetWindowPos()` before it has handled the restore. The window
  manager had already mapped the window, but `WS_MINIMIZE` was still set, and the position change
  asked for the iconic state again. A test program that calls it from posted messages
  (`projects/wm-restore-688`, KWin) stayed minimized in 11 of 11 runs before and is restored in 12 of
  12 now; the same messages without the call were never affected. A disabled window stays
  minimized, as on Windows 10 after Alt+Tab and `SC_RESTORE`; its X window is minimized again too,
  where it was left on the screen before. user32 `input`, `win` and `msg` have no new failure. The
  report comes from dguedry/vstenv (Cubase 14 took many clicks to restore), not reproduced with
  Cubase (issue 688)
- **winex11**: asking for the window properties that dcomp, dxgi, d2d1 and dwmapi set on the
  windows they render to no longer changes the caller's last error. In a process that never
  set one, the name has no atom and the lookup failed with `ERROR_FILE_NOT_FOUND`, which stayed
  as the last error of the user32 call that led there: `EnableWindow( hwnd, FALSE )` returned
  with error 2 (its `WS_DISABLED` change re-sends the window manager hints, which ask for
  `__wine_dcomp_popup_parent`), and the user32 `win` test failed `win.c:3779` in every run.
  With the change it failed in none of 3 runs, and no line appeared that the fork did not
  show before (issue 587)
- **win32u**: the full repaint the fork forces after a window moves or resizes
  (`RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN`) reaches a child window only when it is moved
  as part of a layout: inside a `DeferWindowPos` batch, or while another window's position
  change is still in progress, as when a dialog places its controls from its own resize. A
  child moved on its own keeps its update region and the copied bits, as on Windows. Reaper's
  Preferences dialog grown by 240x160 in twelve steps keeps 10 485 stale pixels without the
  repaint (old frame lines of its group boxes, cut buttons), 8 142 with it inside batches
  only, and none with the layout rule; SynthEdit 1.5's MDI canvas dragged by its title bar,
  the case of issue 260, leaves the same 0 and 33 pixels for a full repaint with and without
  it. The user32 `win` test passes `win.c:10986` (`test_update_region`) in 3 of 3 runs instead
  of failing in every one, and the `msg` test goes from 115 to 101 failures with no new one
  (issue 587)
- **winex11**: a null foreground follows the window manager to a foreign client: the desktop
  window becomes the foreground. JUCE closes its `WS_EX_TOPMOST` menus only once
  `GetForegroundWindow()` leaves the process, and with the foreground stuck at NULL the KM88
  Editor's menus stayed above every other window (issue 85). A report of an X window that no
  longer exists is ignored: during the user32 `win` test KWin named a destroyed window of the
  test process right before `None`, the desktop process took the foreground and the test could
  not take it back (`win.c:3240`, 8 of 14 runs before, 0 of 10 after). A null foreground still
  follows the focus to `xmessage` (issue 587)
- **win32u / winex11**: the window manager gets the application's minimum and maximum track
  size as `PMinSize`/`PMaxSize`. `set_size_hints()` sent them only for windows that are not
  resizable; a resizable window got position and gravity only, so the window manager shrank it
  below the `ptMinTrackSize` of `WM_GETMINMAXINFO` during an interactive resize, win32 clamped
  every step back to the minimum (`DefWindowProc`, `WM_WINDOWPOSCHANGING`) and asked for the
  clamped size, which the interactive resize overrode — after the release the X window stayed
  small while win32 kept the minimum, and the edges win32 placed outside the visible window could
  not be grabbed (vatSys VSCS, 610x318 minimum, X window 430 px wide, giang17/wine issue 21).
  `get_min_max_info()` now caches the track sizes it obtains in the window structure, and the
  driver reads them through `NtUserCallHwndParam_GetMinMaxTrack` in raw pixels without sending a
  message (the hints are updated under the driver's own lock, where application code must not
  run); `PMinSize` goes out for every resizable window, `PMaxSize` only when the application set a
  maximum. Measured with `scripts/repro-521-min-track-size.c` (minimum 400x300) on kwin_x11: an
  interactive corner drag left the X window at 92x41 against win32's 400x300 before (19 `mismatch
  config` warnings), and at 392x266 — the minimum less the frame — after, no mismatch. A
  `ptMaxTrackSize` of 32767 or more on both axes counts as no maximum (on one axis it is that
  limit): Chromium and Electron answer `INT_MAX` instead of leaving the default, mapping that
  size from the window position left the `int` range, and the maximum came out anywhere down to
  the minimum — the window manager got minimum = maximum, took `_NET_WM_ACTION_RESIZE` away and
  kept the window at that size, also when maximizing (Waves COSMOS 17 fixed at 320x500, 1057 of
  1236 hint requests; the repro with `INT_MAX`: "maximum size: 392 by 2147483642" after a corner
  drag before, no maximum after, a real maximum of 900x900 still arrives as 892x866; issue 607)
- **winex11**: `_NET_WM_STATE` requests wait while a state change of the window manager is
  applied. When the window manager changes a window's state, win32u sends the matching
  `WM_SYSCOMMAND` and the application may place its window several times on the way: Electron
  answers `SC_RESTORE` with a `SetWindowPlacement()` to its own remembered normal bounds before
  the window manager's rect is applied. If those bounds cover a monitor, the intermediate rect
  asked for `_NET_WM_STATE_FULLSCREEN`; the request was dropped a moment later but the window
  manager still carried it out, the late answer was taken for a fullscreen the window manager
  had set on its own, and that state is kept on every maximize. Waves COSMOS 17 (normal bounds
  saved as the full monitor) ended up fullscreen after a drag on the title bar of its maximized
  window and could no longer be moved, resized or brought out of fullscreen. The driver now
  marks the window whose state command win32u is applying, records the desired state only, and
  sends the result once the thread processes events again; a fullscreen state at or after the
  serial of a dropped fullscreen request no longer counts as the window manager's own. Measured
  with COSMOS on kwin_x11 (`scripts/608-cosmos-unmaximize-run.sh` in the workspace): the drag
  ended in FULLSCREEN without move and resize actions before, as a normal 1280x720 window with
  both in 3 of 3 runs after; fullscreen set by the window manager on a maximized window and
  Ableton Live's F11 round trip keep their results (issue 608)
- **winex11**: a window that the window manager keeps hidden is no longer minimized. mutter
  (GNOME) hides a decorated X11 window until its frames client, `mutter-x11-frames`, has drawn
  the frame, and a hidden window gets IconicState; `_NET_WM_STATE_HIDDEN`, which mutter and KWin
  set for a minimized window, is not set then. winex11 took every IconicState it had not asked
  for as a minimize and sent `SC_MINIMIZE`. While the frames client is slow, as when it has just
  been started, that reached the application: in a reported log the Arturia Software Center
  2.13.0 setup (Inno Setup) answered by hiding its wizard for good, on the first start after
  login, and the Plugin Alliance installer lost its next dialog (the `msi` entry, issue 762).
  On a window manager that supports `_NET_WM_STATE_HIDDEN`, an IconicState without it is now
  left to the window manager, and the driver waits for it to show the window instead of mapping
  the window again. Measured with GNOME Shell 46 as the X11 window manager and its frames client
  stopped for 2 s (`projects/wm-iconic-frame-765/run.sh` in the workspace): a test window that
  hides itself on `SC_MINIMIZE`, as the Inno Setup wizard does, was gone before and is shown
  without `SC_MINIMIZE` in 3 of 3 runs after; a minimize by mutter or by KWin still reaches the
  application, and restoring the window after it still works (issue 765)
- **wineserver**: hit tests and rectangle mapping work at negative screen coordinates when the
  window's DPI differs from the monitor's. `scale_dpi()` (`server/user.h`) multiplied the
  signed coordinate by an unsigned DPI, so a negative value wrapped around (−780 at 120 → 96
  DPI became 35790769) and `is_point_in_window()` missed every window whose point lay left of
  or above the primary monitor: `WindowFromPoint()` returned NULL, mouse messages went to the
  desktop thread, and the window got neither `WM_SETCURSOR` nor clicks there. Only a DPI-unaware
  (or system-aware) window on a winecfg DPI above 96 with a second monitor at negative
  coordinates reaches the mapping; at 96 DPI `map_dpi_point()` returns before scaling. vatSys
  maximised on a second monitor whose top is at −144 (giang17/wine issue 26, problem 1): the
  band from the client top (−95) to y = 0 — the MenuStrip and the top of the map — took no
  input, so the menus were dead and the pointer kept the map cursor until it left the window at
  the top. The multiplication is now done in signed 64 bits, the form of upstream merge request
  12210 (open, Rémi Bernon). Measured with `projects/menuhit-533/menuhit.exe` (DPI-unaware,
  menu bar, 28 px strip child, map child) at 120 DPI on a nested weston with two Xwayland
  outputs and the primary on the right, window at x = −1000: before, six pointer positions over
  menu bar, strip and map all missed (`WindowFromPoint()` NULL, no `WM_MOUSEMOVE`) and a click
  on the menu bar did nothing; after, `HTMENU`, strip and map hits at the expected logical
  points and the click opened the popup — the same on 11.0 and 11.20. Positive coordinates
  were unaffected before and after.
- **win32u**: a window that loses its window surface for direct drawing no longer gets the
  surface's pixels copied over its client area when a pixel format is set on it. The switch
  happens in the first window position change after the client surface was attached, the
  window DC draws over the attached client window, and the copy landed on top of a frame
  the application had already presented; Dorico 6's Qt toolbar popups (top levels drawn
  through a composition swapchain) came up black in one of four openings when the first
  GL swap won that race. Upstream (11.20) makes the same copy.
- **win32u**: GDI output of a child window that presents offscreen no longer paints over the
  presented frame. The DCs of a window with a pixel format draw straight into the top-level's
  X drawable, which is harmless while the GL or Vulkan client window sits attached on top; a
  child renders offscreen, though, and its frame reaches the top-level only through the copy
  of each present, so the erase that `RedrawWindow(RDW_ERASE)` brings after every resize step
  painted over it until the next present. vatSys presents its Direct3D 11 map about three
  times a second during a modal resize, and the map went blank for most of a drag resize
  (giang17/wine issue 29): 312 of 1801 frames with wined3d on an Xvfb display, 466 of 1172
  with DXVK on the X11 desktop (NVIDIA), against 0 of 2638 screen dumps on Windows 10, where
  the presented frame stays. A window that has presented by such a copy now has its DCs
  bound to the top-level surface, whose flush leaves the child's client area alone; a window
  whose content is GDI drawing keeps direct drawing. After the change: 0 blank frames with
  both renderers, the SynthEdit 1.5 module panel click delivers its pixels and the MDI
  canvases show no episode in the resize measurement, user32 `dce` and opengl32 `opengl`
  pass, user32 `msg` fails in the same places as before.
- **win32u / wineserver**: GDI on a child of a window that presents through an offscreen
  client surface reads and inverts the presented frame. Such a window reaches the screen
  through a copy of each frame into the top-level's X window, and without `WS_CLIPCHILDREN`
  that copy covers its child windows; the window surface of the top-level never holds the
  frame, so the DC of a child returned the surface's initial colour (`GetPixel()` 000000 where
  Windows 10 returns the presented 303030) and XOR output inverted that colour. A system
  caret in a child of a window with a `DXGI_SWAP_EFFECT_DISCARD` swap chain, hidden and shown
  every 10 ms between presents 20 ms apart, was visible in 586 of 750 screen samples, on
  Windows 10 in 1 of 91. A window now tells the server that it presents by copy; the server
  leaves the windows below it out of the surface region unless it clips its children, and
  their DCs are bound to the X drawable, where the frames are. After the change the caret
  shows in 17 of 750 samples, `GetPixel()` returns 303030, and `PatBlt(DSTINVERT)` every
  10 ms differs from the frame in 214 of 450 samples (Windows 10: 29 of 54, before: 306 to
  369 of 450); with `WS_CLIPCHILDREN`, with a SEQUENTIAL or FLIP_SEQUENTIAL swap chain and
  for GDI on the presenting window itself nothing changes, those cases keep their path and
  stay within the spread of the earlier runs. Wine 11.0 reads the
  frame only until the first `SetWindowPos()` of the top-level and the surface's initial
  colour afterwards. The flip model, where Windows shows no GDI output of such a child at
  all (0 of 51 samples), still shows it. user32 `dce` and opengl32 `opengl` pass (issue 712).
- **wineserver, win32u, dxgi**: a top-level window no longer paints over the frames of a flip
  model swap chain below a child with `WS_EX_TRANSPARENT`. Such a child is not clipped out of
  what its parent draws, and with it nothing below it was. Windows 10 paints over GDI output
  and blit model content there too, but never over the flip model (`FLIP_SEQUENTIAL`,
  `FLIP_DISCARD`), whose frames the compositor puts on top; in the fork all of them end up in
  the same surface. The floating windows of Pro Tools 2026.11 are a top-level with a swap
  chain of its own around a transparent container with a Qt 6 window (`FLIP_DISCARD`), and
  Pro Tools invalidates the top-level alone after each move: "MIDI Operations" went empty
  with the first step while the Learn tab was open, and flickered with the Clips tab. dxgi
  now reports the window of such a swap chain with its first present, and the server keeps
  its area out of the visible region of the windows around it. Of 420 captured frames of the
  moving window 364 were empty, now none; the flip model cases of a test program that
  Windows keeps (12 with a transparent container, 8 of them painted over before) all stay.
  user32 `dce` and opengl32 `opengl` pass, dxgi and user32 `win` fail in the same lines as
  before. Direct3D 12 swap chains are not covered (issue 814)
- **win32u**: `EndPaint()` restores the whole caret of a window whose class has `CS_OWNDC`.
  The caret of such a window is drawn through the window's own DC. `BeginPaint()` hid it before
  that DC was limited to the update region, and `EndPaint()` showed it again while the limit
  was still in place, so a caret that reaches beyond the update region came back only inside
  it; the next paint then inverted the rest. With a caret of 31 rows and an update region of
  17, the lower 14 rows were restored after every second paint only (4 of 8), and after every
  paint for a window without `CS_OWNDC`, as on Windows 10 for both (8 of 8, the window redraws
  its update region). `EndPaint()` now releases the DC first. Pro Tools 2026.11 draws the name
  field of its rename dialog at 320x17 through D2D and keeps the edit control behind it at
  640x34, with `CS_OWNDC` and a caret of 31 rows, and invalidates the drawn field every 10 ms:
  a light line of 14 px blinked below the field, visible in 87 to 96 of 180 frames at 60 fps,
  now in 0 to 2 (Xvfb). A rebuild of the dialog shows the line in 0 of 750 screen samples
  instead of 365. On a desktop with KWin and an NVIDIA card the whole caret still shows in 4 to
  8 of 180 frames: in 21 of 1236 paints a present of the dialog's swap chain fell between
  `BeginPaint()` and `EndPaint()`, and the caret then stays until the next present. With the
  same sequence Windows 10 shows the caret rows inside the field in about half of the samples,
  so nothing further was changed in Wine; switching HiDPI off in Pro Tools removes the line
  (see Tested Applications). The cases of the test program in which the window redraws its update region or the
  background is erased give the same rows as Windows 10 at every step. Not changed: for a
  window that does not redraw its update region, Windows leaves the caret rows inside that
  region untouched in `BeginPaint()` and inverts them in `EndPaint()`, with or without
  `CS_OWNDC`; Wine hides and shows the whole caret, as before. user32 `dce` and `edit` and
  comctl32 `edit` pass (issue 711).
- **user32 (cursor and icon images)**: an icon loaded or copied at a smaller size than its image
  is resampled the way Windows does it instead of being stretched in the default `BLACKONWHITE`
  mode, which ANDed together every source pixel that falls on one output pixel: a 256x256 image
  shown at 16x16 came out almost black, exactly the bitwise AND of each 16x16 block. Measured on
  Windows 10 22H2 with an image whose pixels carry their position (`CreateIconFromResourceEx`,
  `LoadImage` and `CopyImage`, DIB and PNG alike): along each axis an output pixel takes the
  source pixel at the centre of its span when the source is more than twice as large (2.5, 2.67,
  3, 4, 5, 5.33, 8 and 16 to 1), and the average of each pair at exactly 2 to 1; Wine now gives
  the same values at all these ratios. Between 1 and 2 to 1 Windows blends with a slightly wider
  filter, Wine blends the two nearest pixels and stays within half a pixel (64 to 48).
  Monochrome images and enlarging are unchanged. Pro Tools 2026.11 shows its session document
  icon, which exists only as a 256x256 PNG, at 16x16 in the captions of its Edit and Mix
  windows: almost black before, now the dark page with the light blue ring as on Windows (mean
  deviation from the Windows capture 4.2 per channel, from a block-centre sample 0.0). user32
  `cursoricon`, with a new test that passes on Windows 10 as well, and comctl32 `imagelist` pass
  (issue 714).
- **user32 (DPI hosting behaviour of a thread)**: `SetThreadDpiHostingBehavior()` keeps the
  value for the calling thread and returns the previous one, and `GetThreadDpiHostingBehavior()`
  returns it; both were stubs that returned `DPI_HOSTING_BEHAVIOR_DEFAULT`. A probe of seven
  calls (the initial value, set and read back, a second thread, the values 2 and -1) gives what
  Windows 10 gives, including `DPI_HOSTING_BEHAVIOR_INVALID` with `ERROR_INVALID_PARAMETER` for a
  value out of range. Windows do not record the behaviour they were created with
  (`GetWindowDpiHostingBehavior()` is still a stub). Taken from Mosen333/wine (Martin Osenkov, branch `d2d1-dcomp-11.23-plugins`, LGPL).
  `user32_test sysparams` fails in the same 8 lines before and after (issue 769)
- **comctl32 (tracking tooltips)**: a tracking tooltip disappears when its tool is deleted and when
  the control is deactivated. `TTM_DELTOOL` hid only a tooltip that the mouse had brought up; a
  tracked one stayed on the screen, and as its tool was gone, `TTM_TRACKACTIVATE(FALSE)` did not
  hide it any more either. `TTM_ACTIVATE(FALSE)` left it on the screen as well, and
  `TTM_TRACKACTIVATE(TRUE)` showed one on a deactivated control. In WinForms these are
  `ToolTip.Show()` followed by `RemoveAll()`, `SetToolTip(control, null)` or `Active = false`. The
  strip tooltips of the vatSys plug-in OzStrips stayed until the next one was shown; its trace has
  the tool deleted before the tracking ends (giang17/wine issue 47).
  `TTM_GETCURRENTTOOL` returns the tracked tool, also during `TTN_SHOW`, `TTN_POP` and
  `WM_WINDOWPOSCHANGING`. Without it `ToolTip.Show(text, control, point)` on a control that has no
  text from `SetToolTip()` appeared next to the pointer instead of at the point, and the `Popup`
  event was never raised. A changed text (`TTM_UPDATETIPTEXT`, `TTM_SETTOOLINFO`) is shown at once
  and not with the next change of the position; without a text the tracking ends.
  All of it follows Windows 10, version 5.82 and version 6. In the twelve message sequences of a
  test program that concern showing and hiding, 25 of 49 steps differed and 3 do now, in both
  versions: tracking a second tool while the first one is shown, which Windows ignores. `TTM_POP`
  hides a tracking tooltip since April (`d9e0e588582`, VSTGUI plug-ins such as Serum 2), confirmed
  by the same measurement. The comctl32 `tooltips` test covers the changes and passes on
  Windows 10, x86_64 and i386. With .NET Framework 4.8 this also needed the focus hint of
  winex11 for a tooltip without an owner window: the exception that lets FL Studio come to the
  front when it starts took the border of the tooltip for a caption, KWin gave it the focus, and
  WinForms hid it after about 12 ms (issue 744). A WinForms test program with fourteen cases now
  gives the results of Windows 10 with Wine Mono and with .NET 4.8 (issue 743)
- **win32u / winex11**: an offscreen Vulkan surface (a child window presenting through DXVK or
  vkd3d) shows the frame it has just presented, not the one before. Such a surface reaches the
  top-level through a copy of its composite-redirected client window right after the host
  present, and on NVIDIA the frame lands in that window 4 to 9 ms later, so the copy took the
  previous frame; an application that presents only when something changes stayed one frame
  behind until it presented again. In vatSys's strip windows with DXVK the selection marker
  followed a selection made on the map only after the next click or scroll in the strip window
  (giang17/wine issue 27); wined3d presents child swap chains through GDI and was not affected.
  `vkQueueWaitIdle()` and `vkWaitForPresentKHR()` both return before the frame is there; the
  window's XDamage event marks it, and the render thread now waits for that event (at most
  100 ms) before the copy, as the GL path waits for its swap. Single presents of a D3D11 child:
  DXVK 64-bit and 32-bit 0 of 6 correct before, 6 of 6 after, wined3d 6 of 6 before and after.
  Continuous presents: 60.2 fps with vsync before and after; without vsync 0.15 ms more per
  frame. Without libXdamage nothing changes.
- **win32u / winex11**: a process that registered the keyboard with `RIDEV_INPUTSINK` gets keys while
  a non-Wine window is active, as on Windows — dinput registers it that way for `DISCL_BACKGROUND`
  keyboards. X delivers core key events only to the focused client, so vatSys's push-to-talk (a
  DirectInput 8 keyboard with `DISCL_BACKGROUND`) only worked while a vatSys window had the focus
  (giang17/wine issue 28, issue 536). win32u now tells the driver when the process gets or loses such a
  keyboard (new `pSetRawKeyboardSink()`, `WINE_GDI_DRIVER_VERSION` 109), and winex11 then selects
  `XI_RawKeyPress/Release` on the root window; a raw key is only sent while no Wine window is the
  foreground, so the key reaches sinks as `RIM_INPUTSINK` and no application gets a `WM_KEYDOWN`.
  Processes without a keyboard sink never select raw keys. Measured on Xvfb with kwin_x11: keys typed
  into a native X window arrive (before: nothing), held keys once down and once up, keys into the
  probe and into a second Wine process are not doubled, a probe without `RIDEV_INPUTSINK` gets nothing.
  Under Xwayland the X server only sees keys typed into Wayland windows if the compositor forwards
  them (KDE: System Settings → Applications → Legacy X11 App Support, `XwaylandEavesdrops`).
  Confirmed by the reporter with vatSys on Plasma 6.7.5 Wayland (Xwayland 24.1.14, a build of
  `d2d1-dcomp-11.20`) with that option at modifier keys only: push-to-talk transmits while a
  Wayland window, an X11 window or vatSys itself has the focus.
- **winex11**: a tablet that is removed before the thread reads its button event no longer ends the
  process. wintab opened the device of the event to query its buttons; without the device the X
  server answers `XI_BadDevice`, and Xlib's default handler exits. The error is expected now, and
  the device is not opened any more, since the query only sends its id. The devel branch had the
  same with every pointer device, and a second defect, both in `update_device_mapping()`, which came
  with Wine 11.17: it opened the device the pointer had switched to, so unplugging a mouse whose
  event was still unread ended the process, and it closed it again, which makes the X server delete
  the events wintab selected for that device: no pen input after the pointer had moved from the mouse
  to the pen (WineHQ bug 59772 reports that for wine-staging and Proton). Measured on Xvfb with an
  XTEST device that wintab takes for a stylus (`projects/xi-device-gone-796` in the workspace):
  removed while the window's thread sleeps, 5 of 5 runs ended on both branches and none does now;
  with an ordinary XTEST pointer the same on the devel branch, while 11.0 was not affected; five
  clicks with the pen gave 0 packets on the devel branch and give 15, as on 11.0. With a Gaomon
  tablet, one run each: pulling the plug after taps of the pen ended the process on both branches
  and does not now, and 15 s of drawing after a click with the mouse gave 1 packet on the devel
  branch and give 1735, with pressure and the side buttons of the pen (issue 796)
- **win32u**: the menu bar of a captioned window is measured and drawn through the
  undocumented non-client theming messages, as on Windows: `WM_UAHMEASUREMENUITEM`
  (0x0094) per item with an item size of 0x16, `WM_UAHINITMENU` (0x0093) before measuring
  and painting, `WM_UAHDRAWMENU` (0x0091) for the bar background and `WM_UAHDRAWMENUITEM`
  (0x0092) per item with a `DRAWITEMSTRUCT` in window coordinates and the states
  `ODS_SELECTED`, `ODS_GRAYED|ODS_DISABLED` and `ODS_INACTIVE`. `DefWindowProc` measures
  and draws the default, so an application that does not handle the messages gets the
  previous result; one that does can override the size and paint the bar itself (the line
  below the bar stays, as on Windows). A single owner-drawn item takes the whole bar back
  to the classic path, again as measured on Windows 10 (32-bit processes included).
  The bar is laid out as on Windows: the items start at the top of the bar and are
  `SM_CYMENU - 1` tall, the extra row of `SM_CYMENU` is the line below the bar, and
  `GetMenuBarInfo` reports the bar as ending where the items end. Wine kept that row as
  a border above the items and drew the line on the first client row, where the
  non-client clip cut it off: the last row of a bar an application paints itself was
  never painted (a light line under Live's dark bar) and the line below the bar never
  visible. Same client area as before, the `todo_wine` on `rcBar` in the user32 menu
  test from 2012 passes.
  Ableton Live 12 makes its menu bar 4 px taller this way and adds the same 4 px when
  sizing its main window; without the measure message the window grew until it hit the
  maximum height and lost its frame (Wine bug 57955), and without the draw messages its
  bar stayed light instead of the dark bar Live paints on Windows. This replaces two
  earlier workarounds for the same bug (suppressed reentrant size-only
  `WM_WINDOWPOSCHANGED`, lifted `window == visible` decoration gate in winex11), both
  removed; transparent (0x00) surface init for ARGB popups; the system arrow is shown
  again when an application hides the cursor and sets none; a new X window gets a shared
  arrow cursor, so an embedded surface of another process (WebView2) that never sets one is
  not left blank once the window manager reparents its toplevel — the arrow is created on
  the shared display connection and synced before the window's own connection uses it,
  since a flush alone let that `XDefineCursor` reach the server first and Xlib ended the
  process with `BadCursor` at its first window (9 of 20 `wineboot` runs in an Arch Linux
  container on Xvfb, 0 of 20 with the sync); cursors are process-local in
  Wine, so a `WM_WINE_SETCURSOR` for an out-of-process child window (WebView2, bridged
  plug-ins) arrived with a handle the receiving process rejected and the previous cursor
  stayed — the owner now publishes each cursor's first frame in a named section and the
  receiver builds a proxy from it; the owned DC of a window hosted below a window of
  another process refreshes its visible region on every `GetDC`, since the move of that
  foreign ancestor never marks it dirty in this process (a composition blit through the
  stale DC landed where the pane had been, over the area the host had just erased);
  `DisplayConfigGetDeviceInfo` answers `DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL`
  with the nominal 1000 (80 nits) instead of failing — SynthEdit 1.5 asks for it about
  twice a second while idle; `WM_ACTIVATEAPP` carries the thread of the previous
  foreground window when the activation comes from another process instead of 0 — with
  0, Dorico 5's audio engine process and Dorico blocked on each other as soon as a
  plug-in editor opened; the CBT hook and the activation messages go out once per
  activation, as on Windows — a window that activates itself again from its `WM_ACTIVATE`
  handler got a second round and recursed until the stack was gone (Wine bug 46274; the
  fix wine-staging carries as `user32-recursive-activation`, with the mark cleared on
  every exit and only by the call that set it). The drawing messages go out only while a visual style is active, as on Windows,
  where they come from the themed non-client painting: Cubase 15 paints its bar through
  them with the theme's MENU class (`OpenThemeData( NULL, L"MENU" )`, `DrawThemeTextEx()`),
  and without an active style that handle is NULL and the bar came up without text. The
  measure message is sent either way, because the size the owner answers with is what the
  window's geometry is built on (Live's main window grows to the maximal height without
  it). Ableton Live's dark bar therefore needs a visual style enabled in winecfg; its
  window geometry does not.
- **win32u**: backport of the Wine 11.21 series for menu bars that are rebuilt while a menu
  opens (Wine bug 10845, the application menu of Propellerhead Reason; five commits by Rémi
  Bernon plus the six test commits of the series, cherry-picked with their origin). A bar
  whose height an item change invalidated is laid out again before it is used: by
  `GetMenuItemRect()` and `MenuItemFromPoint()` (before: an empty item rectangle, no item
  under the pointer), by the item selection of menu tracking and by `HiliteMenuItem()`,
  which now selects the item even when it already has the focus; `get_menu_bar_height()`
  takes the height from `NtUserDrawMenuBarTemp()`. An application that rebuilds its bar in
  `WM_INITMENU` gets a valid rectangle for the selected item and no extra
  `WM_NCCALCSIZE`. One addition of the fork on top: laying out the bar sends the measure
  and init messages above to the owner, which must not happen while the menu is locked, so
  `GetMenuItemRect()` and `MenuItemFromPoint()` lay out an invalid bar before they lock the
  menu (with the series alone the user32 menu test aborted with `BUG: holding USER lock`).
  The height is also laid out again at every `get_menu_bar_height()` call, where the series
  did so only when the items changed (Ableton Live 12, started maximised, had its bar on
  five lines, window top to client 141 px instead of 53; Notepad++ 8.9.8.1 has it on eight
  rows at every window size, 179 px instead of 53, Wine bug 60669). That is upstream's own
  follow-up from Wine 11.22, `b94b54c62b7` by Rémi Bernon, carried as a backport; until
  then the fork laid the bar out again when the width differed or when the window had got
  or lost `WS_CAPTION` since, and the backport took the place of both conditions (same
  line as on the rolling branch). Checked with the user32 menu test in
  both architectures and the menus of Live 12, FL Studio 2026 and Cubase 15; for the
  backport of `b94b54c62b7` with Notepad++, REAPER 7.78 and Cubase Pro 15 through start,
  1000x640, maximised, restored, 560x640 and 1300x800 (window and client sizes as before,
  one row, two at a client width of 560) and with F11 from the maximised window in
  Live 12 (`projects/menubar-592` in the workspace). Wine 12.0-rc3 took the
  `NtUserDrawMenuBarTemp()` commit of the series back (`ca34ce600d9` by Rémi Bernon, Wine
  bug 61027, a distorted menu bar in Lazarus 4.8), carried as a backport: the function
  draws the bar, so computing its height in `WM_NCCALCSIZE` sent `WM_DRAWITEM` to the
  owner of an owner-drawn item, and `WM_UAHDRAWMENU` and `WM_UAHDRAWMENUITEM` to the owner
  of a themed bar. `get_menu_bar_height()` lays the bar out itself again and adds the row
  of the line below it, which had come with the return value of `NtUserDrawMenuBarTemp()`.
  A window with one owner-drawn item in its bar got 6 `WM_DRAWITEM` inside `WM_NCCALCSIZE`
  while it was created and its frame changed five times, none after; the eight cases of
  `menubar-od-test` with a themed bar 5 `WM_UAHDRAWMENU` and 15 `WM_UAHDRAWMENUITEM` each,
  3 and 9 after. The client area
  stays 49 px below the window top and the non-client height 53; REAPER through the window
  states above as before (`projects/upstream-120rc3-backports` and
  `projects/menubar-od-test` in the workspace)
- **wineserver**: a top-level's surface flush no longer overwrites child windows that
  belong to a *different process*. Such a child draws straight into the top-level's
  drawable while the owner flushes its own surface over it with a delay — a black
  one-frame flash over embedded panels whenever the two overlap. Its client rect is now
  subtracted from the surface region, the treatment GL and Vulkan children already
  receive. Affects any application that embeds out-of-process content: FL Studio's hub,
  Ableton Live 12 (WebView2), CEF-based plugin GUIs. Trade-off: a foreign child that stops
  painting without a geometry change leaves its last frame on screen until something
  moves. `WINE_DISABLE_FOREIGN_CHILD_CLIP=1` restores the previous behaviour. The owner
  recomputes that region only itself, so a foreign child that is shown, moved or resized
  after the region was taken now prods the owner's top-level (win32u, the same
  `update_window_state` that window creation already uses) — FL Studio's Browser window,
  open at start with the Sounds tab, went black for ~0.5 s after every activation change
  until it was hidden and shown once, because Chromium's child grew into it after FL had
  taken the region. A foreign child that ends with its thread or process is destroyed by
  the server, which prods the owner as well: before, the last picture of a process that
  was gone stayed in the window of its host (a green child window of an ended client
  process in a blue host window read `00ff00` where it had been, now `ff0000` as on
  Windows 10). A foreign window below a `WS_EX_TRANSPARENT` window of the owner is
  subtracted as well: the transparent window itself does not obscure anything for GDI, but
  the region walk used to skip its whole subtree. WinForms gives a control with
  `BackColor=Transparent` that style, and Power BI Desktop 2.158 hosts each of its WebView2
  views in one; dragging its window by the title bar erases the whole form on every step
  (`RedrawWindow(RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN)` plus `UpdateWindow()`), and
  the flush put that `COLOR_BTNFACE` over the views — 32 grey frames in 195 drag steps of a
  15 fps capture, now none
- **wineserver**: a window that is given a parent of another thread through `SetParent()`
  shares that thread's input only when it is a `WS_CHILD` window, as on Windows. A
  `WS_POPUP` window reparented this way keeps its own thread input: its activation
  deactivates the other thread's window through the foreground switch (a notify,
  `WM_WINE_SETACTIVEWINDOW`) instead of making that window the "previous" of
  `set_active_window()` and sending it `WM_NCACTIVATE`/`WM_ACTIVATE` synchronously. FL
  Studio's bit bridge (`ilbridge.exe`, a 32-bit plug-in in the 64-bit host) reparents the
  plug-in's popup window into FL's frame while FL's main thread waits for the bridge in a
  plain `WaitForMultipleObjects()`; the synchronous send never returned and both processes
  sat there (WineHQ bug 44827, the soft lock on showing the GUI of a bit-bridged plug-in;
  the same hang on un-parenting the window again, with "External window" enabled).
  Measured against Windows 10 with `projects/setparent-bridge-probe` (host blocking in
  `WaitForSingleObject()`, client reparenting across processes): `SetParent()` returns in
  50 ms there with the host's thread input left separate, and the host gets the same
  four deactivation messages once its own thread pumps again; a `WS_CHILD` window created
  under the foreign parent blocks and attaches on both. The editor at 0,0 that
  giang17/wine issue 23 reports is the parent-relative origin of a window that was
  un-parented again, the position Windows gives it too
- **wineserver, win32u**: a thread keeps the foreground when its thread input is attached
  to another thread's or detached from it. The foreground input of a desktop is not a
  reference: when the foreground thread was attached to another thread
  (`AttachThreadInput()`, or a `WS_CHILD` window created in a window of that thread), its
  queue moved to the other input, its own input was destroyed, and the desktop had no
  foreground input any more; when it was detached again, the active window moved to its
  new input and the foreground stayed with the old one. `GetForegroundWindow()` returned
  NULL while the thread still had its active window and the X focus, and nothing set it
  again until the window manager activated the window anew. The foreground now follows the
  queue when the active window it takes along becomes the active window of the new input.
  Measured with the reproduction from giang17/wine issue 49 (five variants, one visible
  window): after attach + detach and after the cross-thread child window the foreground
  was NULL, on the fork as on wine-stable 11.0 and vanilla wine-12.0-rc2, and stays the
  window now, as on Windows 10 in all five; with the attach alone a server trace showed 27
  foreground queries without a foreground input until the desktop thread of winex11 set
  it again, none now. In a sequence of nine attach, activate and detach steps with hidden
  windows of two more threads, 5 steps differed from Windows 10 before and 2 do now: in
  those, `SetFocus()` in a thread that has no active window takes the foreground from
  another thread, where Windows leaves it. With the foreground kept, a deactivation sent
  for a foreground switch can reach a thread after it attached to the thread that took the
  foreground; the handler of that internal message no longer deactivates the active window
  when it is the foreground window (`user32:input` failed with 6 failures in
  `test_attach_input` without this, and has none in 4 runs with it; `user32:win` and
  `user32:msg` fail in the same lines as before). The report ties the state to Ableton
  Live 12 on Xwayland: Live re-centres the pointer while a knob is dragged, Xwayland
  ignores a pointer warp while the cursor is visible, and Live leaves the cursor visible
  while the session has no foreground window, so the knob runs across its range on a few
  pixels of mouse travel (4 of 4 drags in that state, 0 of 88 with a foreground window,
  according to the report)
- **wineserver, win32u**: `SetFocus()` in a thread without an active window leaves the
  foreground with another thread of the process where Windows does. The call activates the
  top-level window, and Wine made that a foreground switch in every case. Windows 10 decides
  by two things: whether the thread has taken the foreground before (with `SetFocus()`,
  `SetForegroundWindow()`, by showing a window, or through a click on one of its windows),
  and whether the thread that holds the foreground confirmed it (`SetActiveWindow()` of that
  thread, also for the window that is active already, `SetForegroundWindow()`, a click). A
  thread that has not taken the foreground yet takes it; a thread that has takes it only
  from a holder that got it with `SetFocus()` and did not confirm it; otherwise the window
  becomes the active window of the thread only. The server keeps both states and answers
  the request of `SetFocus()` accordingly, for the threads of one process, which is what
  was measured. Measured with 51 scenarios of calls in four threads, each run twice on
  Windows 10: 10 were as on Windows before and 27 are now; of the others, 17 first differ
  in a `SetActiveWindow()` step (Wine never takes the foreground there) and 7 at
  `ShowWindow( SW_SHOWNOACTIVATE )` under kwin_x11. The sequence of nine attach, activate
  and detach steps from the entry above is as on Windows in all nine now. On the devel
  branch `user32:input` failed `input.c:5073`, `5074`, `5078` and `5079` (the cyclic part of
  `test_AttachThreadInput()`, which 11.0 does not have) in 4 of 4 runs since the foreground
  is kept across `AttachThreadInput()`, and in 0 of 6 now; `user32:win` and `user32:msg`
  show no failing line that did not fail before, on both branches (issue 771)
- **wineserver, win32u**: `SetActiveWindow()` of a thread that does not hold the foreground
  takes it where Windows does. Wine changed the active window of the thread and nothing
  else, so a window never became the foreground window this way. Windows 10 applies the rule
  of the entry above between the threads of a process: a thread that has not taken the
  foreground before takes it, a thread that has only from a holder that did not confirm it,
  and a take by `SetActiveWindow()` confirms the foreground and leaves the thread its right
  to take it again. The server decides it on the request of `SetActiveWindow()`, for the
  threads of one process, which is what was measured; the foreground of another process
  stays where it is, and so it does for the calls from inside Wine (the activation of
  another window when one is hidden or destroyed, a click on the close button handled by
  winex11, on the devel branch a restore by the window manager). A visible window that
  becomes the foreground window this way is activated on the X side as well. Of the 51
  scenarios of the entry above, 32 were as on Windows before and the 19 others first
  differed in a `SetActiveWindow()` step; all 51 are as on Windows in the run of the build
  tree, 50 in the runs of the installed 11.0 and devel builds. The one left, `j-visible`
  with visible windows of two threads, varies from run to run (kwin_x11 on Xvfb) in a
  `SetFocus()` step inside the foreground input, see the next entry: it differs from
  Windows in 5 of 8 runs without the change and 4 of 8 with it on 11.0, and in 8 of 8 and
  7 of 9 on the devel branch. `user32:input`, `user32:win` and `user32:msg` fail in the
  same lines before and after on 11.0. On the devel branch `user32:win` and `user32:msg`
  fail in the lines they failed in before; `user32:input` fails `input.c:4559` to `4585`
  (a click on a layered window) in 4 of 9 runs, as in 2 of 10 runs the day before without
  the change, and in a run with the server trace `input.c:4559` and `4565` failed while
  none of the 20 `SetActiveWindow()` calls of the test took the foreground (issue 772)
- **wineserver, win32u, explorer**: `AllowSetForegroundWindow()` is implemented, and the owner of
  a notification icon may take the foreground after a click on the icon. The server refuses
  `SetForegroundWindow()` to a process that is not in the foreground and whose last input is
  older than that of the foreground (upstream since Wine 11.0), and `AllowSetForegroundWindow()`
  was a stub that returned TRUE. A click on a tray icon goes to the shell, so the owner of the
  icon has no input: the `SetForegroundWindow()` that a tray menu calls before
  `TrackPopupMenu()` failed with `ERROR_ACCESS_DENIED` from the second or third click on, once
  another process had input, and an application that checks the result shows no menu (Electron's
  tray, Splice according to Mosen333/wine, where the failure was found). Now a process that may
  take the foreground itself passes that on: the threads of the other process count as having had
  input at that moment, until the foreground has input again; explorer does this for the owner
  of an icon before it relays a mouse button message. Measured against Windows 10 with a probe of
  three processes, the clicks coming from a process of their own: the call in the callback
  succeeds 3 of 3 times with a visible and with a hidden owner window, as on Windows (15 of 15
  each over five runs); with a callback that does nothing the foreground stays with the shell on
  both; a background process fails to take the foreground after a click into another window and
  succeeds once the clicked process has called `AllowSetForegroundWindow()` for it; the function
  returns FALSE with `ERROR_ACCESS_DENIED` to a process that may not take the foreground and with
  `ERROR_INVALID_PARAMETER` for a process id that does not exist. With a hidden owner window and
  explorer's standalone tray window, the foreground was back with that window 300 ms later in 2
  of 15 clicks (KWin on the test display; not seen with a visible owner). The explorer commit of
  Mosen333/wine sets the foreground from explorer instead, which also moves it to an owner that
  does not ask for it. The 51 scenarios of the foreground probe of issue 771 are as on Windows
  with the change. Not checked with Splice (issue 769)
- **winex11**: the thread of the foreground window gives the foreground up to the active
  window of the window manager only after `_NET_ACTIVE_WINDOW` changed, not whenever the two
  differ. Every thread tracks the property and its own pending activation request on its own
  X connection. A thread attached to the input of another one can make a window of that
  thread the foreground window (`SetFocus()`, `SetActiveWindow()`); the request then goes
  out on the connection of the caller, and the thread that owns the window has none pending.
  When it handled a state change of the window before the window manager had answered (the
  `ConfigureNotify` of the raise is enough), it still knew the previous active window, took
  that for a switch by the window manager and gave the foreground back. The window manager
  then activated the requested window, the caller followed it, and the two threads requested
  the two windows in turn; which one ended up as the foreground window depended on the
  timing. This is what the `j-visible` scenario of the entry above showed (kwin_x11 on
  Xvfb): in ten traced runs the owning thread took the foreground back in each, the
  `SetFocus()` step sent 5 to 13 activation requests instead of one, and 4 runs ended with
  the wrong window. A thread now notes that the property changed while it
  owned the foreground window and compares only then; with no foreground window the active
  window is followed as before. `j-visible` differed from Windows 10 in 5 of 8 runs of the
  build tree before and in none of 16 after, and in none of 8 runs of the installed build;
  the step sends one request. On the devel branch it differed in 7 of 9 runs before and in
  none of 8 after. All 51 scenarios are as on Windows in two full runs of the build tree and
  one each of the installed 11.0 and devel builds. Switching the active window from outside
  (clicks on the windows of three threads, an activation request without a click, a foreign
  client and back) moves the foreground the same way in 3 runs before and 6 after on 11.0
  and in the run on the devel branch, and `user32:input`, `user32:win` and `user32:msg` fail
  in the same lines before and after on 11.0 (issue 776)
- **wineserver**: the list of the siblings from a given window (`NtUserBuildHwndList()`,
  behind `EnumChildWindows()`) and `FindWindowEx()` from a given child stop at a window that
  is not linked into its parent's z-order. Destroying a window from another thread first
  unlinks it (`set_parent` with no parent); the walk from such a window to the end of the
  children list never got there — it went round the parent's unlinked list, and the server
  with it, at 100 % of a core with every client waiting. Closing Power BI Desktop 2.158 hung
  this way in two of four tries: its WebView2 host thread unlinks a `Chrome_WidgetWin_0`
  while the main thread enumerates that window's siblings
- **winex11, wineserver**: `ClipCursor()` holds the pointer in a plug-in editor that is embedded
  into the window of a Linux host and does not have the X focus, as long as a mouse button is
  pressed. Before, only the server kept the cursor inside the rectangle while the X pointer
  moved on, and each `WM_INPUT` delta contained all the motion before it: 30 steps of 2 px
  added up to 990 instead of 60. Knobs that clip the cursor and turn by the deltas ran away: a
  drag of 60 px took "Length" of Sweet Audio Scintillate from 1.00 s to "Infinite" in REAPER
  through yabridge. 20 px now change a knob by 10 %, the same as in the Windows build of
  REAPER. The pointer is free again when the button is released (issue 753)
- **wineserver**: the children of a window without `WS_CLIPCHILDREN` move along when the window
  is moved while it still has something to repaint. The bits of a moved window are copied except
  where its update region is; without `WS_CLIPCHILDREN` that region covers the children too, which
  have nothing to paint themselves, so their old pixels stayed at the new place. In a test
  program all 46800 pixels of the child were wrong after the move, now none, also with a
  `WS_EX_TRANSPARENT` child and one with a window region. Windows 10 lets the children repaint
  instead. FL Studio with Serum, Serum 2, Dexed and a VSTGUI synth did not show the fault. Found
  and first fixed, in win32u, by Martin Osenkov in Mosen333/wine (issue 769)
- **wineserver**: `NtUnlockFile()` on a range that is not locked returns
  `STATUS_RANGE_NOT_LOCKED` instead of `STATUS_FILE_LOCK_CONFLICT` (backport of 93939c06591
  from Wine 11.12, Alexandre Julliard). Sweet Audio Scintillate 1.1.1 unlocks a settings file
  twice and takes any other error of the second call for a failure: `IPluginBase::initialize()`
  returned `kResultFalse`, and REAPER reported that the plug-in could not be loaded, through
  yabridge as well as the Windows build. It now loads and opens its editor (issue 757)
- **win32u**: a `HWND_MESSAGE` window created while `explorer` is still setting up the
  desktop is a message-only window. `explorer` creates the desktop window first and the
  message window once the graphics driver has set up the desktop; a thread that asked for
  the desktop window in between kept a desktop without a message window, and every
  `HWND_MESSAGE` window it created from then on (ole32's apartment window, for one) became a
  hidden top-level window with an X window, window manager notifications included. Such a
  thread now waits for `explorer` to become idle, like the process that started it, and
  asks again. A program that creates a `HWND_MESSAGE` window from a new thread every 10 ms
  from the moment `explorer.exe` exists in a prefix that was not running got 137 and 134
  top-level windows out of 288 with wine-stable 11.0, all in the first 1.4 s, and none out
  of 290 with the change (three runs, two more as a 32-bit process); the message window is
  still the one `explorer` creates (issue 586)
- **win32u**: backport of 5ac766de7d7 from Wine 11.20 (Rémi Bernon): `wglGetPixelFormat()`,
  `wglSetPixelFormat()` and `wglSetPixelFormatWINE()` use the window's pixel format only
  for a window of the calling process; for a window of another process — the desktop
  window included, which belongs to `explorer.exe` — they use the DC's own format. Before,
  `SetPixelFormat()` on such a DC failed and no context could be created on it. Checked
  with Wine 11.21's `opengl32` test, built from the devel tree: in
  `test_other_process_window_process()`, where a second process sets a format on, creates a
  context for, clears and swaps a window the test owns, 13 checks per run failed before and
  1 after, 64- and 32-bit on llvmpipe; the remaining one (`GL_DOUBLEBUFFER` of a
  single-buffered format reads 1) fails the same way for a window of the own process. The
  other failures of the newer test against this branch are the same before and after. On
  the NVIDIA driver the block fails as with Wine 11.21, three read-backs of the first case,
  plus that `GL_DOUBLEBUFFER` check. On the screen DC (`GetDC(NULL)`) `SetPixelFormat()` now
  succeeds and a context clears and swaps, as with Wine 11.21 (wine-stable 11.0:
  `SetPixelFormat()` returns FALSE, `wglCreateContext()` NULL). Plug-in bridges that create
  their own window and reparent it into the host (yabridge, FL Studio's `ilbridge.exe`)
  render into a window of their own process and take the unchanged path; the test case for
  that (`test_other_process_parent()`) gives the same results before and after (issue 464)
- **win32u / winex11 / winewayland**: backport of dd5f1b7ef90, 8ca623237ee and 022c1ed06cb from
  Wine 11.19 (Rémi Bernon): the EGL backend offers each double-buffered pixel format a second
  time as sRGB-capable. Before, `wglChoosePixelFormatARB()` with
  `WGL_FRAMEBUFFER_SRGB_CAPABLE_ARB = 1` returned no format at all, and a program that
  insists on one got no OpenGL context (Euro Truck Simulator 2, WineHQ bug 60343). A test
  program that asks for 8 alpha bits and sRGB gets 21 formats on the NVIDIA driver and 6 on
  llvmpipe instead of 0, and a 3.2 core context, 64- and 32-bit; without the sRGB request it
  gets the same first format as before. One change of the fork on top: winex11 built the
  attribute list with `EGL_GL_COLORSPACE_SRGB` and passed NULL, as Wine 12.0-rc2 does; with the
  list the default framebuffer reports `GL_SRGB` as its colour encoding on NVIDIA instead of
  `GL_LINEAR`. Every sRGB window format can be made current on X11, 75 on NVIDIA and 50 on
  llvmpipe; on winewayland with NVIDIA 35 of 91 cannot, all of them 16-bit ones, and the same 35
  fail without sRGB. Wine's `opengl32` test: 0 failures (issue 749)
- **win32u / winex11**: backport of the commit of upstream merge request 12489 (Jason A.
  Donenfeld, `4d351f5d3cd`, not merged as of 15.11.2026): the driver gets a `pFlushDisplay`
  entry, `XFlush( gdi_display )` in winex11, that win32u calls when it flushes the window
  surfaces and when a DC is released; `WINE_GDI_DRIVER_VERSION` goes to 110 on this branch.
  GDI calls on a DC without a window surface — a child window inside a top-level of another
  process — queue X requests that only `X11DRV_ProcessEvents()` flushed, and since Wine
  10.17 (`d3cb94b543e`) win32u calls it only when the thread's own X connection has events.
  The output of such a child stayed in the Xlib buffer of its process until that held
  16 KB or the process exited: a second process that fills its child with `FillRect()`
  every 32 ms showed 5.2 s after the first fill or, in some runs, at once (the delay follows
  `XLIBBUFFERSIZE`: 0.5 to 0.6 s with 2 KB, 2.6 s with 8 KB). With the change it shows
  0.1 s after the first fill in 5 of 5 runs; Windows 10 22H2 shows it at its one reading
  after 3.5 s in 3 of 3 runs (`scripts/repro-433-layered-target.sh` in the workspace, place
  `childg`; issue 604)
- **winex11**: the GLX calls whose X errors are caught run without the display lock. This is
  the GLX path, which winex11 takes with `UseEGL`=`N` or without libEGL; with EGL, the
  default, the test program below runs 60 s with 2 and with 8 threads. Creating
  a context (`x11drv_context_create()`) and setting the swap interval
  (`set_swap_interval()`) made their GLX call between `X11DRV_expect_error()` and
  `X11DRV_check_error()`, which keep `gdi_display` locked with `XLockDisplay()`. The GL
  library takes a lock of its own and then sends a request, so a second thread inside the
  library waited for the display lock while the first, holding it, waited for the library.
  With Mesa, which sends through xcb, a thread in `glXCreateWindow()` had asked Xlib to hand
  back the socket and waited for the display lock, and the thread in
  `glXCreateContextAttribsARB()` waited for the socket: the d2d1 tests, which create devices
  on some twenty threads, hung in 2 of 70 runs on Xvfb with llvmpipe (prefix with
  `UseEGL`=`N`), every other thread
  queued behind `wgl_lock`, the user lock of win32u and `XGetDefault()` (issue 617). With the
  NVIDIA driver `glXMakeContextCurrent()` waited for the display lock while
  `glXSwapIntervalEXT()` under it waited for a lock of the driver. The display lock is now
  released for the two calls; the error callback stays installed and the mutex of
  `X11DRV_expect_error()` stays held. A test program in which several threads create a window
  with a pixel format and a context, clear once and release both
  (`scripts/repro-617-glx-context-race.c` in the workspace) got stuck on Xvfb with 8 threads
  after 12 to 20 s in 3 of 3 runs and now runs three times 60 s with about 11,100 rounds each;
  on the NVIDIA card (580.178.04, `UseEGL`=`N`) 2 threads got stuck after 4 to 8 rounds in 3 of 3 runs and
  now make 3,217 rounds in 30 s, 8 threads got stuck after 3 rounds and now run twice 90 s
  with 7,515 and 8,128 rounds. A context of version 9.9 is still refused and the swap
  interval still set on both, and the d2d1 tests ran 40 times in a row without a hang.
  Upstream has the same code at Wine 11.22.
- **Virtual-desktop compositor (winex11)**: windows inside a Wine virtual desktop get
  real per-pixel alpha, which the plain desktop drawable cannot provide. A small
  XDamage-driven compositor assembles frames off screen and composites them through an
  ARGB overlay onto an opaque child window, so translucent plugin popups and drop shadows
  blend correctly instead of showing black or leftover pixels
- **File drops that open a dialog (winex11)**: an application that shows a modal dialog
  from `IDropTarget::Drop()` (an import or overwrite prompt after a file is dropped from a
  file manager) hung in the drop: the dialog appeared unpainted and took neither mouse nor
  keyboard input. winex11 called `Drop()` from its XdndDrop event handler, and no X event
  is processed while an event handler runs. The drop is now posted as a driver message and
  performed from the message loop; `XdndFinished` goes to the source after it, as before.
  Measured with a test window whose `Drop()` shows a message box and a GTK 3 drag source
  under KWin: before, and on Wine 11.0, the box answered neither a click nor Return until
  the process was ended; now the click closes it and the source sees the drag end. A
  `Drop()` that returns at once and a drop on a `WM_DROPFILES` window behave as before.
  WineHQ bug 46522 describes the hang for FormatFactory, Audacity, Ableton Live 9 and Total
  Commander; none of them was tested here (issue 686)
- **Drops on child windows and `DragLeave()` after a drop (user32)**: backports of
  e0d2ddb409c from Wine 11.9 (Bernhard Übelacker, WineHQ bug 59425) and 8ca473d0c6a from
  Wine 11.14 (Zhou Zhang). A file dropped on a child window that accepts files
  (`DragAcceptFiles()`) while its top-level window does not was delivered as `WM_DROPFILES`
  to the top-level window, with the point in that window's coordinates; it now goes to the
  child (test window: before in the main window at 246,183, now in the child at 146,83).
  And a drop target got `DragLeave()` right after a successful `Drop()`; now it gets it
  only when the drag leaves the window or is cancelled (issue 698)
- **Closing a window while a menu is open (winex11)**: a close request from the window
  manager that arrived while a context menu was open (`wmctrl -c`) ran the application's
  close handling inside the menu loop, which keeps the mouse capture: a "save changes?" box
  shown from `WM_CLOSE` appeared but took no clicks until Escape was pressed. winex11 now
  ends the menu of the thread before it posts `SC_CLOSE`, the order Windows 10 shows for a
  click on the close button and for Alt+F4 (test window under KWin with `wmctrl -c`: before,
  and on Wine 11.0, the click on No did nothing; now it closes the window). Under KWin a
  user does not reach this path: a click on the close button only closes the menu, since
  winex11 grabs the pointer while a menu is open (a second click closes the window; Windows
  10 does both with one click), and Alt closes the menu before F4 arrives, on Wine 11.0 as
  well. dguedry/vstenv reports the hang for Cubase 14 with a click on the close button under
  Cinnamon (issue 685)
- **Keyboard input into out-of-process content (wineserver, winex11)**: a process that
  translates keys for a window owned by *another* process now has the whole thread input
  family attached, derives the AltGr modifier from the passed key state rather than from a
  process-global cache of the last X11 event, and posts a finished IME result string as
  WM_CHAR as well. Together these make typing work in embedded WebView2 fields, including
  AltGr characters such as `@`, `\` and `€` on non-US layouts
- **Lock keys (winex11)**: when the CapsLock, NumLock or ScrollLock state of X differs from
  Wine's, the driver sets the toggle bit directly instead of sending a lock key press and
  release before the next key. Wine starts with every toggle off, so with NumLock on at
  login (Plasma's default) every application saw a NumLock press nobody made, in its window
  messages, low-level hooks and raw input; DirectInput 8 reads raw input, and vatSys's key
  binding dialog captured NumLock instead of the key pressed. With any `WH_KEYBOARD_LL` hook
  on the desktop the mismatch never settled (WineHQ bug 60059): the pair came before every
  key press and release, and with CapsLock typed text changed case at random. Measured with
  a 32-bit DirectInput 8 test, ten keys, NumLock on: before 1 fake `DIK_NUMLOCK` without a
  hook and 20 with one, the toggle left off; now 0 and the toggle on, as on Windows 11. A
  lock key changed while no Wine window had the focus is no longer replayed to hooks
- **Idle wake-ups of the SDL controller bus (winebus)**: the `winedevice.exe` that hosts
  `winebus.sys` kept one thread waking about 900 times per second for as long as a
  wineserver ran, also with no game controller attached. SDL is initialised there without
  its video subsystem, and without one `SDL_WaitEventTimeout()` does not block: it polls
  its event queue every millisecond until the timeout. While the SDL bus has no device,
  the thread now polls once and sleeps 20 ms; with a controller attached it waits as
  before. Measured with SDL 2.30.0 in an idle prefix: 922 to 933 wake-ups per second
  before, 50 now (0.9 % of a core on the desktop before, 0.1 % now; 3.4 % on an i7-5600U
  before). With a virtual Xbox 360 pad attached 911, unchanged; a hotplugged pad reached
  `sdl_add_device()` 61 ms after udev announced it (63 ms before), and its button and
  stick changes reached XInput within 3 ms. Builds without SDL do not have the thread
- **Application compatibility layers (win32u)**: an entry under
  `Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers` (HKCU or HKLM) named
  after the full path of the executable applies, as on Windows. Wine looked up only the
  file name, which Windows 10 22H2 ignores (measured with a test program); the file name
  and the default value stay as Wine extensions. The vatSys plugins OzStrips and Maestro
  write `DPIUNAWARE` under the full path of `vatSys.exe`. Without it vatSys became system
  aware later in its run, and from wine-11.16 on its strip bays stayed empty: their
  panels, created under the WinForms parking window while the process was still unaware,
  could not be moved into the system-aware bay forms, because `SetParent()` refuses
  windows of different DPI awareness. With only the full-path entry, vatSys on 11.20 now
  creates the four strip bay devices again (six `DXGID3D10CreateDevice` instead of two)
  and leaves no panel in the parking window. Windows created before the process awareness
  is set follow it once it is set since the next entry, so the reparenting succeeds
  without a layer as well. The `HIGHDPIAWARE` layer (the "Application" choice of the high
  DPI override) makes the process per monitor aware, version 1 (`0x12`), as measured on
  Windows 10 22H2 in 32 and 64 bit (`projects/dpi-layer-507`); Wine made it system aware.
  `SetProcessDPIAware()` returns TRUE without changing the last error once the awareness
  is set, by a layer or an earlier call; it left `ERROR_ACCESS_DENIED` behind
- **DPI awareness of windows created before the process sets it (win32u, server)**: a
  window created while the process DPI awareness is still unset takes the awareness once
  the process sets it, as on Windows. Measured on Windows 10 22H2
  (`projects/dpi-process-503-probe`): every window of the process created before
  `SetProcessDPIAware()` or `SetProcessDpiAwarenessContext()` reports the process
  awareness afterwards, whatever thread context it was created under and on whichever
  thread, children included; a window whose awareness is already higher keeps it (a
  system-aware window stays system aware when the process declares itself unaware). Wine
  fixed the awareness at creation. WinForms applications that load WPF late (vatSys)
  create their first forms unaware, WPF then calls `SetProcessDPIAware()`, and from
  wine-11.16 on `SetParent()` refuses to move the earlier, unaware panels into the later,
  system-aware forms (`ERROR_INVALID_STATE`), which left the vatSys strip bays empty
  without a `DPIUNAWARE` layer. Now the `create_window` request carries
  `NTUSER_DPI_CONTEXT_FLAG_PROCESS` while the process awareness is unset, the server
  marks the window (children and reparented windows take the mark of their parent), and
  the new request `set_process_dpi_awareness` raises the marked windows of the process
  when it sets its awareness. Window rectangles are not rescaled (not measured on
  Windows; at 96 dpi there is nothing to rescale). Covered by `user32/tests/sysparams.c`
  (`test_dpi_context`, `test_SetProcessDpiAwarenessContext`); the test program's
  results for Windows 10, Wine before and after lie next to it in the project
- **Direct2D window targets with DXVK (winex11)**: the window of an `ID2D1HwndRenderTarget`
  renders offscreen when its swap chain is a Vulkan one. d2d1 marks such a window so that a
  child is attached to its top-level instead, because wined3d presents it through GDI and
  the blit of an offscreen window never comes. DXVK presents through the Vulkan swap chain,
  and attached, the window stayed black: vatSys's strip bays and its VSCS panel on X11 (and
  under Xwayland, as reported), while its map, a Vulkan child without the mark, rendered.
  Now they render offscreen like the map. OpenGL surfaces, wined3d's default renderer,
  keep the attached path
- **GDI present for a Direct2D window target with child windows (d2d1)**: an
  `ID2D1HwndRenderTarget` whose window has child windows when it is created gets no DXGI
  swap chain on a device that is not wined3d. It renders into a GDI-compatible texture, and
  `EndDraw()` blits the texture's DC to a window DC taken with `DCX_USESTYLE`, which clips
  the children of a `WS_CLIPCHILDREN` window — the way the DC render target presents.
  vatSys's VSCS window is such a child, with WinForms children (the Add Freq panel, the
  Text page) on top of it. wined3d presents a child window's swap chain through GDI and
  winex11 blits an offscreen Vulkan surface, so the children stay visible there; winewayland
  attaches DXVK's Vulkan client surface as a `wl_subsurface` above the top-level surface
  that holds the GDI children, and they were covered (reported with 11.20 + DXVK +
  winewayland; measured in a Plasma Wayland login and reproduced with a test program in a
  nested weston: 0 of the 12 800 pixels of a red GDI grandchild visible, all of them with
  this change, the wined3d and winex11 runs unchanged). The path costs one GPU-to-CPU copy
  per present (VSCS repaints every 500 ms); only windows with children at creation time and
  only `B8G8R8A8` targets take it. `WINE_D2D1_HWND_GDI_PRESENT=0` disables it, `=1` takes it
  on wined3d too, `=2` for every window target
- **Minimised windows under the Wayland driver (winewayland)**: backport of 7310a48e3d1,
  3972b7b5337 and 8d64701d80b from Wine 11.8 (WineHQ bug 59577). Minimising sets
  `WS_MINIMIZE` and moves the window to (-32000,-32000); the driver did not tell the
  compositor and kept a 160x24 surface that stayed so on every configure, so a window
  minimised from its title bar remained a bar that could be neither clicked nor restored
  (Notepad on KWin 5.27, Plasma Wayland). Now the driver minimises through
  `xdg_toplevel_set_minimized`, sends no `unset_maximized`/`unset_fullscreen` for a minimised
  window, and restores it with `SC_RESTORE` when the compositor sends a configure;
  3972b7b5337 fixes a use-after-release of the window rects in the configure handler. On
  KWin 5.27 the window comes back through Alt+Tab, a click on its task bar entry does not
  restore it (the same with Wine 11.20, which has the three commits). Only the Wayland driver
  is affected; the fork default is winex11 through Xwayland
- **Fractional scaling under the Wayland driver (winewayland)**: backport of 1632129903c and
  204d2fb3453 from Wine 11.12 (`wp_fractional_scale_v1`). The driver took the scale of a
  surface from the DPI of the process, so on an output scaled by the compositor a window
  was passed on at its pixel size in logical units and drawn larger and scaled up: a
  900x600 window as 900x600 logical units on an output at 125 %, 1125x750 on the screen. It
  now takes the scale the compositor announces per surface: the same window is 720x480
  logical units and 900x600 pixels on the screen, a maximized window has the pixel size of
  the output (1094x704 for 875x563 logical units), and the viewport of an OpenGL client
  surface is scaled the same way. Measured from the protocol trace in a nested KWin 5.27 at
  scale 1.25, with the same values as Wine 11.21; at scale 1 nothing changes. Only the
  Wayland driver is affected (issue 506)
- **Buffer swaps of windows that are not shown, under the Wayland driver (winewayland)**:
  with a swap interval other than zero `eglSwapBuffers()` waits for the frame callback of
  the previous swap — NVIDIA's egl-wayland without a timeout — and a compositor does not
  send the callback for a surface that is not shown. When a window was hidden, minimized or
  destroyed, the next `SwapBuffers()` did not return: the rendering thread stopped, a hidden
  child window stayed frozen after it was shown again, and a Direct3D device (wined3d
  presents from its command thread) was never released, so the process stayed after its
  windows were gone — vatSys after a clean close, in 2 of 2 runs. The driver now sets the
  EGL swap interval to zero and throttles itself: it requests a frame callback before each
  swap and waits for it at the next one for at most 100 ms; once a callback is missed the
  swaps go on every 16 ms until it arrives. Measured on KWin 5.27 with NVIDIA 580 and
  egl-wayland 1.1.18: a visible window stays at 60 frames per second, a hidden or minimized
  one goes on at 58-61 instead of none, a second window drawn by the same thread keeps its
  rate, and vatSys ends after a clean close in 3 of 3 runs. A Vulkan swapchain in FIFO mode
  (DXVK with a sync interval) blocks in `vkQueuePresentKHR()` the same way and is not
  changed. Only the Wayland driver is affected (issue 510)
- **Owned windows under the Wayland driver (winewayland)**: a managed window with an owner
  was an `xdg_toplevel` unrelated to the toplevel of its owner — the driver never called
  `xdg_toplevel_set_parent()` — so the compositor raised an activated owner above the
  windows it owns: vatSys's VSCS, strip bays and Error Window went behind its maximized main
  window. The driver now sets the nearest mapped owner as the parent, when the toplevel is
  created and again for all windows of the process when a toplevel gets its first buffer or
  goes away, so an owned window shown before its owner and an owner hidden and shown again
  are covered. It keeps track of the parent the compositor has for each window and drops a
  relation that would close a cycle (a protocol error) before setting a new one, as the
  owner of a window can change without the driver being told. Measured on KWin 5.27 from
  its window list: owned windows have their owner as parent and stay above it after it is
  activated, also maximized; in vatSys the six owned windows and a dialog stay above the
  main window. An owned window with `WS_EX_APPWINDOW` gets a parent too — Wayland has no
  group transient as used under winex11 — and whether a task bar still lists it is not
  measured. Only the Wayland driver is affected (issue 508)
- **Scroll bar size (win32u)**: the default `ScrollHeight` and `ScrollWidth` are 17 px
  (-255 twips) as on Windows — measured on Windows 10 22H2, where
  `HKCU\Control Panel\Desktop\WindowMetrics` carries -255 and
  `GetSystemMetrics(SM_CYHSCROLL)` returns 17 — instead of 16 px (-240), unchanged since the
  metrics became scalable (a657e5f6efa, 2013). WinForms sizes an auto-sized horizontal
  `TrackBar` to `SM_CYHSCROLL * 8 / 3`: 42 px instead of 45, and the sliders of vatSys's
  Display Settings, which paint their value from row `Height / 2 + 10`, cut the digits. The
  default goes into a new prefix; an existing prefix keeps the value in its registry
  (`reg add "HKCU\Control Panel\Desktop\WindowMetrics" /v ScrollHeight /d -255 /f`, the
  same for `ScrollWidth`, brings it in line)
- **Glyphs FreeType refuses (win32u)**: a glyph `FT_Load_Glyph()` rejects is drawn empty
  with the advance from `hmtx` instead of failing, and the ABC widths of a glyph that still
  fails are zero: `GetTextExtentPoint32()`, `GetCharABCWidths()` and the `DrawText()`
  measurement left them uninitialised, and whatever the stack held became the width.
  TerminusTTF-Bold 4.39 has a `.notdef` whose instruction count exceeds
  `maxp.maxSizeOfInstructions` (`FT_Err_Too_Many_Hints`), every control character maps to
  it, and WinForms measures a tab for the shortcut column of every drop-down menu: vatSys's
  menus opened across the screen, 30 849 px wide with Wine 11.20 and 32 475 217 px wide and
  blank with 11.0 (WineHQ bug 60548 reports the same menus with the same font). Windows
  draws nothing for the glyph and advances 8 px at 16 px (measured on Windows 10); so does
  Wine now
- **Embedded bitmap strikes in GDI metrics (win32u)**: `GetGlyphOutline(GGO_METRICS)`,
  `GetCharWidth32()`, `GetCharABCWidths()`, `GetTextExtentPoint32()` and the `DrawText()`
  measurement take the advance of a font's embedded bitmap strike when the face has one at
  the current ppem, and the ClearType rasterisation draws the strike's pixels as the mono
  one already did; the grey formats keep the outline. Before, every glyph was loaded with
  `FT_LOAD_NO_BITMAP` for everything but `GGO_BITMAP`, so a face whose strike is wider than
  its hinted outline was measured narrower than it was drawn. Windows 10 reports the
  strike's advance for `GGO_METRICS`, the ABC widths and `DrawText(DT_CALCRECT)` under every
  quality and font smoothing setting and draws the strike for NONANTIALIASED, DEFAULT and
  CLEARTYPE quality (reference VM; `GetCharWidth32()` and `GetTextExtentPoint32()` on that
  build still report the outline, on the reporter's Windows the strike — Wine now gives the
  strike throughout). TerminusTTF-Bold 4.39, shipped with vatSys, has strikes at 12 to
  28 ppem, and those at 14 and 18 ppem are one pixel wider than the hinted outline: vatSys
  sizes its strip fields from `TextRenderer.MeasureText("_")` on the 18 px font (reporter's
  reading of the IL) and draws them with DirectWrite, whose GDI-compatible layout already
  took the strike (10 px per glyph), so every field was one pixel per character too narrow
  and the callsign ran past its box. Wine's own Tahoma and Tahoma Bold carry strikes at 8 to
  16 ppem that Microsoft's Tahoma does not have, with advances that differ from Windows
  (11 ppem: `i` 2 px against 3, `g` 6 against 7); faces from the Wine data directory keep
  their strike for the mono rasterisation only, as before. Remaining difference: Windows
  trims the strike to its ink for the ABC split and the black box (`_` at 18 px: 1/8/1 and
  8x1 against 0/10/0 and 10x18 here)
- **Web fonts among the host fonts (win32u)**: WOFF and WOFF2 files are left out of the GDI
  font list. fontconfig lists them, FreeType unpacks them, and win32u registered them under
  the `Fonts` key like any other host font, but dwrite cannot open them:
  `IDWriteGdiInterop::CreateFontFaceFromHdc()` failed with `DWRITE_E_FILEFORMAT` for such a
  face, the call JUCE 8 maps the font GDI picked back with. They are not among the formats
  Microsoft documents for `AddFontResource()` either. With Debian's `roboto-fontface`
  package 4 of 3445 faces ("Roboto Cn", from `.woff2` files) got no DirectWrite face, none
  does now, and the other faces are the same. Values an earlier start left under the
  `Fonts` key are removed at the first start. A family that the host has only as a web font
  is no longer offered; fonts an application loads from memory are not checked (issue 763)
- **win32u (`SPI_GETFONTSMOOTHINGCONTRAST`)**: the contrast is reported as 1400, the default of
  Windows, while none is stored. The answer was 0, which was also written into the registry of
  every new prefix; a stored 0 counts as unset now. JavaFX divides by the value, so all its LCD
  text was drawn black and unsmoothed, visible in the Steinberg Download Assistant (issue 319)
- **win32u (menu item bitmaps)**: a 32-bit bitmap in a menu item is blended with its alpha
  channel. It was copied, and the transparent part of an icon came out black (issue 194)
- **win32u (device contexts from before the first pixel format)**: when the first pixel format
  is set on a window, the DCs it has already handed out are bound anew. They went on painting
  into the window surface, which is no longer copied to that area; a composition target in an
  embedded window was updated only on `WM_PAINT` (issue 366)
- **wineserver (cursor after `ShowCursor()`)**: the pointer comes back when an application that
  had hidden it shows it again, also when no cursor is set at that moment. WebView2 content
  hides the pointer while a slider is dragged, and it stayed away until it had left the window
  and entered it again (issue 104)
- **wineserver (`AttachThreadInput()` and pending input)**: a thread that is attached to
  another thread's input takes its mouse capture and the hardware messages it has not read yet
  along. They stayed with the old input and were lost. JUCE attaches every thread it creates to
  the message thread; Minimal Audio Current starts 16 of them from the mouse-down handler of
  its favourite button, the button-up message was lost, and the button reacted to every second
  click only (issue 353)
- **dwmapi (`DwmGetCompositionTimingInfo()`)**: `qpcVBlank` is the vertical blank to come, not
  the last one. Ableton Live 12 accepts only a value that lies ahead, rejected every sample and
  ran its compositor timer with a rate that was not a number; it now measures 60.00024 Hz
  (issue 120)
- **winex11 (hidden top-level windows)**: a top-level window that is not shown renders
  offscreen, so what OpenGL draws into it can be read back. HALion Sonic renders its Anima 3D
  view into a hidden window and copies it into the editor; the view showed old screen content
  upside down or a plain colour (issue 341)
- **winex11 (activation and window state)**: the main window of FL Studio no longer opens
  behind the other windows: its frame was mapped with the hint not to focus it, because a child
  window of it held the foreground (issue 52). `_NET_ACTIVE_WINDOW` requests carry a time
  stamp; mutter ignores those without one, and the window could not be activated again (issue
  76, from shibco/ableton-linux). A mapped window is not handed to the window manager any more:
  an open drop-down list turned into a decorated dialog under the pointer and swallowed the
  first click (issue 111, from shibco/ableton-linux). A `_NET_WM_STATE` request the window
  manager does not answer is dropped when fullscreen changes; Ableton Live 12 kept its
  fullscreen geometry without decorations on the way out, with the menu bar 34 pixels off its
  hit test (issue 130)
- **winex11 (virtual desktop)**: an application survives when the virtual desktop it runs in is
  torn down or replaced. Four X errors ended the process in that case, among them one on the
  window that confines the pointer and one on a colour map that was already gone. A process
  that starts while the desktop is being created no longer ends up outside of it, and the
  shadow of a popup keeps no opaque seam after it has been moved over the edge of the desktop
  (issue 143). Reproduced with the Kurzweil KM88 editor
