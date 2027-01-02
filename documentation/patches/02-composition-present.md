# DirectComposition, DXGI, Direct3D 11 and WineD3D

Part of [PATCHES.md](../../PATCHES.md): the changes of this branch to these parts of Wine, one entry
each. *Above* and *below* refer to this file.

- **DComp**: IDCompositionDesktopDevice implementation with a D2D1 bitmap rendering path,
  dirty-rect clipping and DIB+BitBlt presentation; IDCompositionDevice3/4/5, composition
  and dynamic textures, D3D11 BeginDraw and surface handle export; rootless visual trees
  composited onto the target window at ~60 Hz, cross-process targets, backdrop capture;
  the backdrop under a transparent page is taken from the window only for a target's
  first composition buffer (where two captures in a row agree) and is final from then on,
  black after a size change — reading it back before every composite composited the
  window's own stale pixmap memory and our own earlier frames under the page (FL Studio's
  Sounds tab started offline: nested old frames after a resize, a ghost of the offline
  card after a tab switch); when a hosted target moves, the area it leaves is handed back to the host only after a
  round trip on our X connection, so the host's repaint cannot overtake the blit that is
  still on its way (a docked WebView2 pane dragged in FL Studio left 3 px strips of the
  plugin image behind, 30-70 px on a fast drag); the visual tree is serialized against the
  composite walk: `SetContent()`, `AddVisual()`, `RemoveVisual()`, `RemoveAllVisuals()`, the
  dynamic texture's `SetTexture()` and the last `Release()` of a visual take a tree lock under
  which the walk snapshots the leaves with a reference each, and the readback runs outside
  it — Chromium's compositor thread sets content and commits while the tree timer composites
  the same target in the window's thread (measured with Ableton Live 12), so the texture a
  leaf was being read from could be released under the walk, the access violation reported
  for Power BI Desktop in giang17/wine pull request 24; `SetRoot()` holds a reference on the
  root visual, which it never did (an application that releases its own reference after
  `SetRoot()` left the target with a dangling pointer); a `Commit()` from another thread than
  the window's no longer composites the tree in the caller but posts the composite to the
  window's thread (`WM_WINE_DCOMP_COMMIT_COMPOSITE`), where the tree timer runs it as well —
  measured with Ableton Live 12, Chromium's compositor thread entered the composite of a target
  while the timer pass was still inside it, and both wrote the composition buffer and blitted it;
  a target's delivery is clipped to what the targets of its process that lie above it in the
  window tree have on the screen, the order the DWM composes them in — the GDI visible region
  of the target's DC does not clip a `WS_EX_TRANSPARENT` sibling of an ancestor (for GDI
  painting that sibling is painted afterwards and covers the lower window again), so the
  covered targets kept delivering and the last one to deliver won. Power BI Desktop 2.158
  keeps its five views in five WinForms hosts over each other, all visible and all
  `WS_EX_TRANSPARENT`, each with a WebView2 inside: the main window showed the views in turns,
  200–330 ms each, five brightness levels in an 8 s capture; now one, and the four covered
  targets paint nothing. Nested targets are not ordered here, they are blended into one
  frame as before; targets of other processes are not seen (`WINE_DCOMP_STACK_CLIP=0`
  turns it off). The clip is computed at most every 50 ms, but anew for a `WM_PAINT` of a
  window it takes something away from: with the position the upper window had before,
  the delivery that answers the `WM_PAINT` left the area just uncovered out, and nothing
  delivered it again. A Serum 2 under a second one in FL Studio 2026 kept stripes of the
  plug-in frame after the upper one was dragged away (106299–122811 of 378304 pixels in
  five drags, none in seven after). Found by Martin Osenkov (Mosen333/wine
  `261c3c99e48`), whose rule skips the clip where the server clips the upper window itself
  and so leaves the case of a `WS_EX_TRANSPARENT` one; a composite that finds a swapchain leaf with nothing published is held
  back for up to 250 ms and the window keeps the frame it shows, as the DWM keeps the last
  composed frame until the next `Commit()` — Chromium replaces its swapchain on every resize
  step, and the old one takes the properties wined3d published on its window with it before
  the new one has presented (5–81 ms per step, median 40), so the composite timer delivered
  the tree without that leaf: the backdrop alone. Power BI Desktop 2.158 went black over the
  whole window for one to four frames on resize steps and on every switch between maximized
  and normal; in colour-marked captures 13 of 15 and 22 of 25 such events covered more than
  half the window before, 0 of 12 and 0 of 25 after. The strip a growing window gains before
  Chromium follows still shows the backdrop (`WINE_DCOMP_HOLD_ABSENT_LEAF=0` turns the hold
  off); `WINE_DCOMP_REFUSE` makes `DCompositionCreateDevice()`, `DCompositionCreateDevice2()`
  and `DCompositionCreateDevice3()` fail with `E_NOTIMPL` as vanilla Wine does — `1` in every
  process that sees the variable (child processes inherit it), or a comma-separated list of
  names, each matched against the executable of the process and against the module that
  called the function — to check whether an application runs correctly without DComp.
  `msedgewebview2.exe` keeps DComp in a plug-in host and refuses it in its WebView2 processes;
  `Serum2.vst3` refuses one plug-in and leaves the others in the same host on DComp. The
  calling module is the plug-in itself for JUCE 8 and VSTGUI plug-ins and `msedge.dll` for
  WebView2 (measured); dcomp names it in the log with every device it creates and every one
  it refuses, so the name to use can be read there. Unlike `WINEDLLOVERRIDES=dcomp=d` the DLL still loads, which the modules that
  import it statically need to load at all (129 of 186 dcomp users in the test prefix: JUCE 8
  plug-ins, Steinberg's `graphics2d.dll`, Studio Pro's `cclgui.dll`). Measured with it, the
  plug-ins in REAPER on Xvfb: Serum 2 (VSTGUI) draws its editor through a plain swapchain,
  pixel-identical at rest; Cymatics Hotline (JUCE 8, Direct2D) creates its composition
  swapchain, never presents and stays black. Power BI Desktop 2.158 on an NVIDIA desktop: the
  WebView2 155 GPU process ends on a breakpoint exception in `msedge.dll` and is restarted five
  times, the window stays black and in the end no WebView2 process is left — the same as with
  `dcomp=d`. Per module, REAPER with Serum 2 and a JUCE 8 plug-in open at the same time and
  `Serum2.vst3` refused: Serum 2 takes the plain swapchain and draws pixel-identical, Cymatics
  Hotline on Xvfb and EPROM - Memory Rites on the NVIDIA desktop keep their composition swap
  chain and present as without the variable. Off by default
- **DComp overlay (`WINE_DCOMP_HUD=1`)**: dcomp writes four lines into the top left corner
  of the frame it is about to deliver — the path the content took (`surface`, `swapchain`
  for a swapchain of this dxgi under a tree without root content, `readback foreign` for a
  swapchain of another dxgi, `texture`), the adapter of the device behind the largest leaf
  from `IDXGIAdapter::GetDesc()`, the size of the content and of the client area, and the
  frames built and delivered per second with the mean cost of a texture or swapchain
  readback. DXVK draws its own HUD into the Vulkan swap image at `Present`; its composition
  swapchain presents into a hidden window and a DComp surface is never presented at all, so
  in plug-ins on these paths that HUD has nothing to appear on, whichever device is
  underneath. The adapter line tells the implementations apart: DXVK reports the Vulkan
  device, wined3d the name from its card table. Measured in REAPER on an NVIDIA RTX 2000
  Ada: Serum 2 shows `surface` and `NVIDIA GeForce GTX 470` on the builtin d3d11 and
  `NVIDIA RTX 2000 Ada Generation` with DXVK set up for `reaper.exe`; Korg Trinity with
  DXVK shows `readback foreign`, `NVIDIA RTX 2000 Ada Generation` and 6.7–6.9 ms a readback
  at 1382x806 and 1459x851; EPROM - Memory Rites shows `swapchain` and
  `NVIDIA GeForce GTX 470` in the same DXVK host, because its page is drawn by the WebView2
  process, which the per-application override does not cover. Drawn on the composite of a
  tree without root content and on the present of a surface root. A swapchain root of this
  dxgi is a window handover that wined3d presents itself; there the lines go out as a layer
  that wined3d draws into every frame it presents, the path reads `handover` and the last
  line the presents per second, taken from wined3d's count of the frames it drew the layer
  into (issue 590). Trinity on the builtin dxgi shows `handover` and 66 presents a second
  at 1382x806, TruePianos in the 32-bit bridge of FL Studio 2026 `handover` and 5 a second
  at 1191x540 — an idle plug-in reads 4 or 5, the presents of dxgi's 200 ms timer on the
  target window. The region delivery below the coverage threshold and the layer route of
  a tree's leaves have no overlay, nor does a Vulkan swapchain of wined3d. The box covers
  what is under it and an idle tree is delivered again when the lines change, once a second
  at most. Off by default; without the variable none of the overlay code runs (three
  reproducers and `dcomp_test` with 554 tests give the same results as before, and the
  three plug-ins in REAPER show no overlay)
- **DComp on a layered top-level without attributes**: a rootless visual tree whose target
  is a top-level window with `WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP` and no layered
  attributes is presented with `UpdateLayeredWindow()`, composited over a transparent
  backdrop and with its per-pixel alpha. Windows shows such a window only through the DWM;
  winex11 does not map a layered window before it has attributes, so the GDI blit of the
  rootless path left it unmapped for good (reported for NinjaTrader 8's embedded WebView2
  chat, WineHQ bug 58921; the chat itself turned out to be a child target of another process
  and needed the wineserver changes below). The dxgi swapchain bind already gave this window class an opaque
  `LWA_ALPHA`, but only for a swapchain bound as root content. Measured app-free over 16
  combinations of top-level/child target, four extended styles and root/rootless content:
  the two that failed (top-level, layered without attributes, rootless tree) now render,
  the other 14 are unchanged, and a tree covering half the window leaves exactly the
  uncovered half transparent
- **DComp leaves in the presented frame**: a visual tree that covers only a sliver of its
  window — a transport playhead, a selection rectangle — used to be delivered *after* the
  application's present by reading back the window and blitting, a race no CPU-side blit
  can win. Such leaves are now composited into the buffer that is about to become the
  frame, in the GL present path. Measured on Fender Studio Pro 8: the playhead was missing
  in 14.9 % of captured frames before and 0.0 % after. A layer nobody draws would hide the
  leaves in every frame, so dcomp returns to the blit path on its own after about 200
  undrawn deliveries. The Vulkan present path is untouched
- **DComp in 32-bit processes**: dxgi and dcomp agree on the name under which the
  composition window of a swapchain is stored. The name was formatted with `%I64x` from a
  pointer-sized argument, so in a 32-bit process its upper half came from the stack, dcomp
  never found the window and took every composition swapchain of the process for one of
  another process: in the dcomp tests 18 of 18 swapchain leaves went the foreign-swapchain
  way and none was handed to wined3d, now all 18 take the path of a 64-bit process.
  `DCompositionCreateDevice*()` with a NULL object pointer returns `E_INVALIDARG` instead
  of crashing, `AddVisual()` of a visual to itself no longer hangs the next walk of the
  tree, and a reference visual that is not a child is rejected, all as measured on
  Windows 10. dcomp has tests now (`dlls/dcomp/tests`): device creation, the visual tree,
  targets, surfaces and the leaf properties written for wined3d -- 266 tests without a
  failure on Windows 10, 554 on the fork with the 97 known differences marked.
- **DComp target windows that a third party subclasses**: dcomp and dxgi hook the window
  procedure of a composition target, and both told by the installed procedure whether
  their hook was in place. A plug-in that subclasses its own window after them, or
  comctl32's `SetWindowSubclass()`, hid both: the next `CreateTargetForHwnd()` on the
  window hooked a second time and the procedures called each other in a ring until the
  stack was gone. oeksound soothe3 1.0.6 creates two targets on its editor window and
  subclasses it in between; inserting it in REAPER through yabridge ended the Wine host
  with a stack overflow (giang17/wine issue 32, reported by kn9ff with the analysis, a
  reproducer and the patch the fix starts from). Both now keep on the window what their
  hook calls next for as long as the hook is in the chain, and a message that no target
  claims goes there, so a third party below the hook stays in the chain as well. A test
  with six orders of hooking and releasing: three ended in the ring before, one of them
  without return, and a fourth lost the third party's procedure once the target above it
  was released; all six pass, 64- and 32-bit. soothe3 1.0.6 itself, inserted in REAPER 7.82
  (the Windows build under Wine, not through yabridge), creates its two targets, draws and
  lets REAPER exit cleanly
- **DComp surface draws start with a clean Direct2D context**: `IDCompositionSurface::BeginDraw()`
  hands out a new `ID2D1DeviceContext` for every draw. An application may leave a clip, a layer or
  a transform behind at `EndDraw()`; on Windows 10 the next draw of the surface starts without
  them, while a Direct2D context that is used again keeps a clip and a transform. The surface
  reused one context, and the editor of Fuse Audio Labs Bucket-500 2.7.0 (VSTGUI), which leaves
  one clip per frame, was cut to the area of its first partial update from then on: it looked
  frozen after "Start Trial" or the first knob drag. Measured with
  `projects/dcomp-bucket500-freeze/clip.cpp` (nothing, a clip, two clips, a transform, one pop too
  many or a layer left behind): 6 of 6 cases as on Windows 10, 4 before; five pointer moves on and
  off the buttons of the editor each repaint it, before only the first two did. A new context
  costs about 10 us per frame on NVIDIA and 42 us on llvmpipe in a frame with text (issue 809)
- **DComp surface presents keep up with 60 frames per second**: a `Commit()` within 15 ms of the
  last present is held back and collected into the next one, because an application can commit
  several hundred times a second while a knob is dragged. The 15 ms were counted from the end of
  the present, so its own cost came on top, and an application that commits every 16.7 ms had
  every second frame held back. They are counted from slot to slot now, the timer for a frame
  held back waits only for the rest of its slot, and the pause after a present is at least as
  long as the present was. Serum 2 (demo 2.1.4 in REAPER, NVIDIA), the list of its preset browser
  scrolled with the mouse wheel, visible updates per second before and after: 30.5 and 59.9 at 60
  notches per second, 34.9 and 63.8 at 70, 41.2 and 64.0 at 120, 49.9 and 66.0 at 300, with the
  same picture at the end. `WINE_DCOMP_PRESENT_SLOT=0` restores the old counting (issue 822)
- **UIAnimation**: `UIAnimationManager2` and `UIAnimationTransitionLibrary2`. Wine ships
  only the version 1 classes, so an application that creates the version 2 pair while
  bringing up its Direct Composition engine fails there. Applications built on the CCL
  framework — Fender Studio Pro 8, PreSonus Studio One 6.6 and newer — then abort with
  "This application requires Windows 10 or later", the framework's generic alert for a
  graphics engine that did not start, not a version check
- **DXGI**: composition swapchain, FLIP_SEQUENTIAL preservation, DComp popup handling,
  monitored fence support. The swapchain-to-window mapping is published on the desktop
  window, whose property list is shared across the window station, so it is keyed by
  owning process id — otherwise a host application and its WebView2 child can allocate a
  swapchain at the same address and resolve each other's window; the reblit timer of a
  DComp target window presents only on the thread that presents the swapchain — JUCE
  does so on the window thread and needs the timer's present, Qt Quick presents from a
  render thread, and a second presenting thread left one of the two asleep in wined3d's
  frame latency wait (Dorico 5 froze when an entry of its VST instrument menu was picked).
  `IDXGIDevice2::EnqueueSetEvent()` sets the event once the commands queued before the call
  have completed, from a thread pool callback, and returns at once, as on Windows (S_OK, and
  E_INVALIDARG for a NULL or invalid handle, measured on Windows 10). It was a stub, upstream
  as well; Chromium calls it after the first present of every swap chain it composes, and on
  failure skipped its wait for the GPU and wrote a dump of about 112 MiB into the Crashpad
  folder of the host instead — eleven had collected in the main prefix, ten of WebView2 hosts
  and one of Native Access (issue 659). `IDXGIOutput::WaitForVBlank()` waits for the next
  boundary of the output's refresh period, taken from its current display mode, instead of
  a fixed 16 ms (from Berny23, giang17/wine pull request 35). JUCE 8 dispatches its repaints
  once per call, so a window that repaints on every vertical blank was paced at 62 Hz
  whatever the monitor's rate: at 144 Hz it drew 62 frames per second, now 145 (Xvfb); at
  60 Hz 59 to 61 either way (X11, NVIDIA). The call returns only once the boundary has passed; returning just
  before it gave a second vertical blank within the same period in 7 of 7200 calls. Upstream
  returns E_NOTIMPL, JUCE 8 then never refreshes its window (WineHQ 56799), and its VBlank
  thread checks its exit flag only after a successful call, so destroying the window waits
  forever. The per-frame FIXMEs of `IDXGISurface1::GetDC()`, `IDXGISwapChain::GetDesc()` and
  `SetMultithreadProtected()` of d3d10 and d3d11 are printed once (same pull request)
- **D3D11**: ID3D11Fence with CPU timeline semantics. `DiscardResource()` and
  `DiscardView()` are implemented, backported from Wine 11.18 (five upstream commits,
  including the fixes for buffers without a structure byte stride, the sub-resource index
  of array textures and the resource reference leaked by `DiscardView()`); before that
  they were stubs whose FIXME made up 95 % of the log of a 9.5-minute Reaper session,
  because a WebView2 plug-in issues `DiscardView()` dozens of times per second
- **D3D11 shared textures**: `IDXGIResource1::CreateSharedHandle()` and
  `ID3D11Device1::OpenSharedResource1()` were stubs returning `E_NOTIMPL`. Qt WebEngine 6.10
  hands every Chromium frame from Chromium's D3D11 device to the device of the Qt Quick
  scene graph through that pair, inside one process, so the web content never reached the
  window: in Pro Tools 2026.11 the Avid sign-in page of the dashboard stayed
  empty, while the DevTools protocol returned its text and a complete screenshot. Both
  functions now work for 2D textures created with `D3D11_RESOURCE_MISC_SHARED_NTHANDLE`,
  within one process. The handle is an NT handle that can be duplicated and closed. The
  device that created the texture gets the texture itself; any other device gets a texture
  of the same description that is filled when it is opened and again when the creating
  device flushes after a write (wined3d devices share no GPU objects, the contents travel
  through system memory). A test program with two devices (64- and 32-bit) reads the initial
  data and, after `Flush()`, an `UpdateSubresource()`, a `ClearRenderTargetView()`, a draw
  and a `CopyResource()` of the creating device on the other one, as on Windows 10 22H2
  (a VM without a GPU, default adapter and WARP; there a read right after the flush is
  sometimes one write behind). Three differences from Windows remain: a write on the opening device does not
  reach the creating one, a handle does not keep the texture alive (opening it after the
  last reference is gone fails with `E_INVALIDARG`), and a handle resolves only in the
  process that created it. A frame that is written, flushed, shared, opened and released
  the way Qt WebEngine does it takes 1.7 ms at 565x788 (the Pro Tools page), 5.7 ms at
  1920x1080 and 21.6 ms at 3840x2160 in a 64-bit process, 13.9, 62.9 and 252 ms in a 32-bit
  one (NVIDIA RTX 2000 Ada); a flush without a write takes no measurable time. In Pro Tools
  the first 33 pairs of calls after the dashboard opens all succeed, the sign-in page is
  drawn and the sign-in works (issue 715). Upstream has shared resources for the Vulkan renderer in
  review (merge request 12897)
- **D3D11 format support**: `CheckFormatSupport()` handed out what the backend can do with
  the texture standing in for a format, so a typeless format was sampleable and a render
  target, integer formats were filterable, blendable and resolvable, D32_FLOAT was readable
  by shaders while R32_FLOAT had no comparison sampling, and the bits that are properties
  of the format itself — `DISPLAY`, `CAST_WITHIN_BIT_LAYOUT`, `BACK_BUFFER_CAST`,
  `SO_BUFFER` — were never set. FNA3D gates its swapchain on `DISPLAY` (WineHQ bug 56383).
  Measured on Windows 10 for every DXGI format at feature levels 9_3 to 11_1: the answer is
  restricted by what the format is (typeless, integer, depth, depth view, compressed, sRGB,
  video) and completed with the format's own properties, `TYPED_UNORDERED_ACCESS_VIEW` needs
  11_0. `CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2)` was `E_NOTIMPL`; it now reports
  typed UAV stores, the guaranteed R32 loads and atomics, and fails like Windows when no bit
  applies (tiled resources, logic ops and shared resources are not reported, consistent with
  the `D3D11_OPTIONS` the device returns). Two `todo_wine` in the d3d11 and d3d10core tests
  are gone; the tests pass on Windows 10 in both architectures
- **FP16 swapchains**: DXGI presents an `R16G16B16A16_FLOAT` swapchain as scRGB — its
  values are linear and are encoded for display, on SDR outputs too. wined3d copied them to
  the window unencoded, so everything drawn into such a swapchain was too dark. GMPI, the
  framework behind SynthEdit and its plug-ins, renders into one as soon as
  `CheckFormatSupport()` reports `DISPLAY` for that format (see above): SynthEdit's tiled
  panel background came out at 2,8,86 instead of 25,50,157, its structure view at 105
  instead of 172. The present blit now encodes a floating-point back buffer to sRGB; a probe
  writing 0.5 reads back 188 in the window (128 before), 8-bit swapchains are unchanged. The
  Vulkan renderer presents it through a `B8G8R8A8_SRGB` swapchain image for the same reason
  (it fell back to `B8G8R8A8_UNORM` before, or took a float surface format in the non-linear
  sRGB colour space where one was offered).
  A flip-model FP16 swapchain on a child window is presented by the GDI blit like an 8-bit
  one, through an 8-bit sRGB copy made on the GPU. The blit needs a format GDI can read,
  which a float back buffer is not, so since the format reports `DISPLAY` those swapchains
  had been presented through GL. SynthEdit's window resized in steps 85 ms apart paints
  202–222 frames per run instead of 123–144, with 3–5 gaps of 170 ms or more between frames
  instead of 18–25 (KWin X11, NVIDIA); the picture is identical between the two paths.
  `CheckColorSpaceSupport()` and `SetColorSpace1()` answer by the back buffer format, the
  rule DXVK applies as well: scRGB only for `R16G16B16A16_FLOAT`, sRGB for every other
  format (`SetColorSpace1()` accepted sRGB only, also for FP16, and the check was `E_NOTIMPL`)
- **WineD3D**: composition buffer with dirty rect accumulation, GL buffer recycling pool
  (70 % RSS reduction), and a `vs_out` initialisation that no longer trips NVIDIA's shader
  compiler warnings. Client threads that wait for the command-stream thread (a map that
  goes through the CS, a full queue, a busy resource) block on an event instead of
  yielding in a loop — while the CS thread sits in a vsync'd swap, the loop cost a full
  core per waiting thread; Kontakt 8, which maps dynamic index buffers through the CS
  every frame, went from 66 % to 3 % on its render thread. The one wait that protocol
  cannot serve is the STOP packet at device destruction: the CS thread releases the
  queues on its way out and must not touch the command stream afterwards, so it sets
  the event unconditionally from a copied handle and the destroying thread waits for
  that — a device released while the CS thread was still busy used to hang the process
  (Cubase 15 probes and releases a D3D11 device before its splash). What remains on NVIDIA is the
  driver's own busy-wait for the vblank in the CS thread (`wined3d_cs` at ~95 % for a
  static window); `__GL_YIELD=USLEEP` in the environment makes the driver sleep instead
  and takes it to ~5 % at the same frame rate. The frame latency wait in
  `wined3d_cs_emit_present()` counts its waiters and a woken waiter passes the signal on:
  with one flag and one auto-reset event, the second of two threads presenting
  swapchains of the same device was never woken (two threads at 20000 presents each hung
  in 3 of 3 runs, 10 of 10 complete now). A client thread that waits for the command stream in a finish or a
  resource-idle wait releases the global wined3d mutex for the wait and takes it back
  afterwards, so threads of different devices no longer serialise on each other's CS
  thread — SynthEdit's WPF chrome (D3D9) and its GMPI canvas (D3D11) at every resize
  step, where the canvas thread spent ~106 of ~120 ms per step on the mutex, none now.
  The wait for queue space keeps the mutex (the producer has captured the queue head),
  and every waiter on the progress event counts itself and passes the signal on, since
  two threads of one device may now wait at once (Cubase 15's video engine and GUI hung
  on the single signal otherwise). The gamma ramp is saved when an application first
  sets one and restored only then: reading and restoring it for every swapchain was two
  X round trips under the mutex, 6–82 ms each while the X server is busy with a resize
  (WPF creates a swapchain per resize step), and the restore also undid a night-light
  ramp set outside Wine whenever a windowed D3D application exited. A viewport update
  that does not change the state emits no packet (d2d1 set it per primitive). With the
  Vulkan renderer a buffer the CPU does not access is no longer uploaded through a BO in
  device-local memory, which the CPU cannot map: the initial data of a
  `D3D11_USAGE_DEFAULT` buffer aborted the process on an assertion (SynthEdit 4 s after
  start, `VK_ERROR_MEMORY_MAP_FAILED`). Such uploads go through system memory, as upstream.
- **Backports from Wine 11.20** (six upstream commits, cherry-picked with their origin):
  the `cs_queue` fields are aligned to cache lines so the client and the CS thread no
  longer share one, the queue pointers are published with `WriteRelease()` instead of a
  full `InterlockedExchange()`, the GLSL program key compares the pixel shader ID first
  and `parse_channel_desc()` no longer calls `strlen()` (wined3d); `media_source_start()`
  no longer reads an uninitialised stream count (winegstreamer, Wine bug 60241); and a
  `RtlWaitOnAddress()` entry is unlinked with release semantics and re-checked with acquire
  semantics, so a waiter cannot see its address cleared before the unlink is visible
  (ntdll, the queue the wake-up of a critical section below runs through)
- **Backports from Wine 11.21** (nine upstream commits plus one test, cherry-picked with
  their origin): the QPC values the audio drivers return with a capture buffer and a stream
  position are passed through instead of being converted with `stamp * 10000000 / frequency`
  — Wine's counter already counts 100 ns from `CLOCK_BOOTTIME`, and the product overflowed a
  signed 64-bit integer after about 25.6 hours of system uptime (all four drivers; built
  here: winealsa, winepulse); a failed Vulkan swapchain recreation no longer leaves the
  destroyed swapchain and its freed semaphores referenced for the next present (wined3d, Wine
  bug 58935); `parse_effect_inputs()` fetches the `Inputs` property again after adding
  `MinInputs`/`MaxInputs`, which can reallocate the property array, and the failure paths of
  `d2d_effect_create()` and of the WIC target initialisation release what they created
  (d2d1); a font-set property pointer starts out NULL and the `HIDDEN` flag of a variation
  axis is tested after the byte swap, not before (dwrite); and the flatness of a Bézier curve
  is measured relative to its start point, so curves far from the origin are no longer split
  into many more points than needed, while a curve with non-finite points or zero flatness no
  longer loops forever (gdiplus, Wine bug 60041). The test of the translated curve is taken
  without the warp-path tests next to it upstream, which came after 11.0
- **Backports from Wine master after 11.21** (seven upstream commits, cherry-picked with their
  origin): a thread terminated after it has sent its `init_thread` request but before the
  server has read it no longer blocks forever in `read_reply_data()` with its pipes — the write
  end of the reply pipe is closed right after it is sent to the server, so the read sees
  end-of-file (ntdll, Wine bug 60663; adapted to the 11.0 `server_init_thread()`); a request
  that takes an fd from the client no longer returns the `STATUS_INVALID_CID` that a stray fd
  of an already terminated thread leaves behind, so `NtCreateThreadEx()` no longer reports a
  thread it created as failed (wineserver, Wine bug 60672); `CreateCustomFontCollection()`
  skips a file the font-set builder does not support instead of failing the whole collection
  (dwrite, Wine bug 60626); `ID2D1TransformedGeometry::Tessellate()` applies the geometry's
  own transform, which it computed and then dropped (d2d1); and three failure paths release
  what they hold (d2d1: the shared bitmap, the factory reference of a gradient stop
  collection, the effect vertex buffer). Measured with `scripts/repro-post-1121-backports.sh`:
  eight threads that each create 500 suspended threads and terminate them right away lost
  68–78 creations per run to `STATUS_INVALID_CID` (in one run already the creation of a worker
  thread) and left 736–801 Unix threads and 6636–6909 fds behind in the process; now none of
  either in three runs. A 10×10 rectangle geometry scaled by 3 tessellated to 10×10, now to
  30×30; a custom collection of `win.ini` and `tahoma.ttf` failed with `DWRITE_E_FILEFORMAT`,
  now it holds one family. `d2d1_test d2d1` (llvmpipe) and `dwrite_test layout` fail in the
  same places before and after. Not taken: the transform-graph rework of the same week (Wine
  bug 60677) — on 11.0 no draw path reads the render info of a custom effect's transform
  nodes, and the rework turns the creation failure for a node that is no draw transform into
  an effect created without render info
- **Backports from Wine 11.22** (three upstream commits, cherry-picked with their origin): the
  Unix side of crypt32 opens a certificate file as a stream and closes it once —
  `import_certs_from_file()` closed the descriptor with `fclose()` and
  `import_certs_from_path()` closed the same number again, which hits whatever descriptor
  another thread was given in between (crypt32); a host root certificate that cannot be added
  to the cached store is skipped, where the code went on to set a property on and free a
  certificate context it had not received (crypt32); and a resource lookup with an explicit
  language ID that has no locale tries that ID, its neutral language and the neutral language
  again — since the preferred-UI-language backport from Wine 11.17/11.18 such an ID dropped
  out of the search list and `FindResourceEx()` failed (ntdll, Wine bug 60748). Measured with
  `scripts/repro-1122-backports.sh`: a resource stored only under language `0x8301` was not
  found (`ERROR_RESOURCE_LANG_NOT_FOUND`), now it is; opening the `ROOT` system store ended one
  `close()` with `EBADF`, the second one on `/etc/ssl/certs/ca-certificates.crt` (strace), now
  none; both probes give the same results on the Wine 11.22 build
- **Backports from Wine 11.23** (seven upstream commits by Nikolay Sivov, cherry-picked with
  their origin): a rounded rectangle that is a member of a geometry group is streamed into the
  group's path at its own place — its arcs carried a rotation of 90 degrees and four of the
  eight points had the radius applied with the wrong sign (d2d1); the arc-to-Bézier conversion
  maps the centre of the ellipse with the off-diagonal matrix elements in the right order,
  which moved the arcs of a rotated ellipse (d2d1); a geometry group that is streamed through
  a transformed geometry keeps the transform (d2d1); a contextual lookup reads its sequence
  lookup records as pairs of sequence index and lookup index, where every record after the
  first was read from the wrong offset (dwrite); a character map of format 10 is read with
  its 32-bit header fields (dwrite); a text layout that cannot allocate its cluster arrays
  clears the pointers it freed (dwrite); and an EUDC collection releases the font file stream
  when the family data cannot be created (dwrite). Measured with a test program through
  `ID2D1Geometry::GetBounds()`: a group holding the rounded rectangle (10,20)-(110,70) with
  radii 10 and 5 gave (-0.15,7.19)-(110.15,77.81), now (10,20)-(110,70); a group holding a
  transformed geometry (translation 100,50) of a group with the rectangle (0,0)-(10,10) gave
  (0,0)-(10,10), now (100,50)-(110,60); a path with one large clockwise arc from (100,100) to
  (200,150) of an ellipse with radii 80 and 40 rotated by 30 degrees gave
  (46.18,49.29)-(200.00,150.74), now (86.14,44.20)-(230.37,150.00), against
  (86.14,44.22)-(230.37,150.00) from the centre parametrisation of the arc. The Wine 11.23
  build gives the same three results. The d2d1 tests give the same counts before and after
  on both architectures
- **d3d11**: the immediate context exposes `ID3D11VideoContext1` (the methods beyond
  `ID3D11VideoContext` are stubs). WebView2 runtime 154's GPU process queries it right after
  `ID3D11VideoDevice1` while initializing DirectComposition and aborts with a CHECK when the
  query fails; it crashed six times at startup until Chromium fell back to a software
  compositor, which is also the configuration the tooltip crash below surfaced in. With the
  interface the first GPU process survives and composites normally.
- **d3d11**: `ResolveSubresource()`, `CopyResource()` and `GenerateMips()` ignore a NULL resource or
  view instead of dereferencing it, for D3D11 (immediate and deferred context) and D3D10. All 36
  cases of eleven calls with NULL and a control are as on Windows 10, where only `UpdateSubresource()`
  faults; 18 of them faulted only here before. Guitar Rig 7 resolved from a texture whose
  creation had failed and ended about 8 seconds after its start on llvmpipe (issue 780)
- **d3d11**: on feature level 11_0 an 8xMSAA texture is created with 4 samples when the driver has no
  more. The feature level guarantees 8 samples for the common formats, llvmpipe stops at 4, and
  Qt 6 creates such textures without asking: the window of Guitar Rig 7 stayed black there and
  is complete now. `GetDesc()` returns 8, `CheckMultisampleQualityLevels()` still reports what the
  driver has. A driver with 8 samples (NVIDIA) is not affected. The d3d11 and d3d10core tests
  have the same failures as before on llvmpipe (issue 780)
- **opengl32, winex11**: a window with a single-buffered OpenGL pixel format shows what is drawn. An
  application that ends its frame with `glFlush()`, as is usual without a second buffer, got an
  empty window in 11.0, on NVIDIA and on llvmpipe: a new context did not know that it draws to the
  front buffer (backport of 59c0d332094 from Wine 11.8, and of 6802b32b385 from Wine 11.1, which corrects
  the copy back, both Rémi Bernon). On Mesa that copy reads a front buffer EGL does not have and erased the
  picture, so the back buffer is preserved over the swap there (`EGL_BUFFER_PRESERVED`), which
  Wine 12.0-rc3 needs as well. `projects/gl-single-buffer-755` draws full frames, full frames with
  `SwapBuffers()` and 24 squares one after the other: all right now on both drivers, before only the
  one with `SwapBuffers()`. `opengl32_test opengl` has no failure, as before. The report comes from
  dguedry/vstenv (Flux:: FluxCenter; issue 755). The copy back did not happen in 11.0, though: win32u
  did not load `glBlitFramebuffer()`, which the NVIDIA driver of the test machine hid because it
  copies on a swap. On a hybrid laptop with PRIME render offload FLUX:: Center stayed black and
  every other square was missing (report by manub5, giang17/wine issue 54). The function is loaded
  now, the scissor test of the application no longer limits the copy, and `SwapBuffers()` is followed
  by one as well; Wine 12.0-rc3 needs the last two. With a libEGL that makes the two buffers take
  turns (`flip/` in the project) 5 of 7 cases failed in 11.0 and 2 of 7 in 12.0-rc3, none now.
  On the laptop of the report (RTX 3060, driver 580.196.07) FLUX:: Center draws in 5 of 5 starts and
  all 24 squares are there with build 1625, black and 12 of 24 with build 1616 (tested by manub5)
- **opengl32 / win32u**: a context that was passed to `wglShareLists()` works when the DC of
  `wglCreateContext()` is gone. Wine 11.0 creates the destination context again on its next
  use; `win32u_wgl_context_reset()` destroyed the driver context first and then looked the
  pixel format up through the creation DC. After `ReleaseDC()` of that DC (a cache DC), with
  its handle given to another window, or with its window destroyed, the lookup failed and
  the context was left without driver context. `wglMakeCurrent()` then ran `strlen()` on the
  NULL result of `glGetString( GL_EXTENSIONS )` inside the Unix call with the WGL lock held:
  it returned FALSE, nothing was current, and the next WGL call of the process waited for
  the lock forever. The editor of a Waves plug-in (API-550A, WaveShell1-VST3 17.1) in REAPER
  stayed black and REAPER froze. Three changes: the context is created again with the pixel
  format stored in it (what c62a2c3c810 from Wine 11.2 does, without its split of the driver
  entry, which changes `struct opengl_funcs`); backport of ea502304ffb from Wine 11.2 (Rémi
  Bernon): the tracked attributes are copied into the new context on a temporary window
  instead of the creation DC — a clear colour set before `wglShareLists()` was lost once
  the DC was released; and the extension string is checked before it is measured (code
  replaced upstream in Wine 11.7). `sharelists.exe` (workspace `projects/wgl-sharelists-599`,
  eight cases, 64- and 32-bit, llvmpipe): 4 of 8 cases failed before, three of them with a
  teardown that never returned, the same with wine-stable 11.0; all 8 pass now, as on the
  11.22 branch. Wine's `opengl32` test: 4998 executed, 37 todo, 0 failures before and after,
  64- and 32-bit. The API-550A editor draws in REAPER, also after closing and reopening it
  twice (`:99`, llvmpipe) (issue 599)
- **wined3d**: a GDI present of a window below a top level of another process blits
  through a fresh cache DC instead of the one held since the swap chain was created.
  That DC keeps the device origin and visible region of the window's position at that
  time: `invalidate_dce()` runs in the process that moves a window, so a move of the
  foreign ancestor never marks it dirty in the presenting process. FL Studio's bit bridge
  (`ilbridge.exe`) parents the plug-in's popup into FL's frame; after the frame was
  dragged, every present of the plug-in's Direct2D swap chain (the GDI readback path, the
  window has no X window of its own) still landed at the old position — the plug-in
  image stayed there while the frame at the new position showed only the borders FL
  copies along at each drag step (dense vertical lines with a mouse drag, the "stripes"
  of issue 479). Measured on `:99` with a 400×150 px drag in 40 px steps: all presents
  after the drag went through the held DC at the old origin; with the fresh DC the image
  follows the frame and nothing is left behind. The held DC stays as it is, a GL context
  that is not forced to GDI is bound to it
- **wined3d**: a GDI present follows `WS_CLIPCHILDREN` and `WS_CLIPSIBLINGS` of the window also
  when they change after the swap chain was created. The DC held since then keeps the clipping
  the style asked for at that time. Pro Tools 2026.11 creates the swap chain of its floating
  "Clip Effects" window first and sets `WS_CLIPCHILDREN` when it puts the panel (Filters, EQ,
  Dynamics) into the window, a JUCE 7 window drawn with GDI: each present of the window went
  over the panel, which left a grey box, with parts of the panel after a click on a clip. The
  present now takes a fresh cache DC once the style differs, as it does below a top level of
  another process. A test program with a GDI child in a window with a swap chain (child window
  or top-level, the style never set, set before or after the swap chain, or removed, four swap
  effects) agrees with Windows 10 on what is visible after a present in all 32 cases, 24 before;
  the wrong ones were `SEQUENTIAL` and `FLIP_SEQUENTIAL`. The dxgi tests end with 66 failures as
  before (issue 815)
- **wined3d**: the frame of a composition swap chain that is repeated in its window is always a
  finished one. On `WM_PAINT`, on activation and every 200 ms the window's thread copies the last
  frame to the window again, and it read the buffer in which a present was putting the next frame
  together on another thread. With two layers on the window (one target with topmost and one
  without) that buffer holds the lower layer alone for a moment: the editor of oeksound soothe3
  turned black for one or two frames, 5 to 15 times in 38 s with REAPER for Linux and yabridge
  without a compositor (giang17/wine issue 34). Finished frames now go into a buffer of their own,
  and the window's thread reads that one. In a test program with a black layer below an opaque one
  that presents 60 times a second, sampled about 1700 times a second for 30 s, the window was black
  3 times before with the timer alone and 90 times with 161 repaints a second, for 6 ms on average,
  and not once now. The additional copy takes 0.15 ms per present at 940x520 (1.26 ms before, 1.41
  now, llvmpipe). The two-target test agrees with Windows 10 in the same 39 of 52 lines as before,
  the dxgi tests end with the same 66 failures (issue 820). soothe3 1.1.1 itself, filmed at 60
  frames per second for 38 s per session without a compositor, has no black frame with build 1664
  in nine sessions with REAPER for Linux and yabridge (six on Intel, three on NVIDIA with PRIME
  render offload) and three with REAPER for Windows; build 1625 had 3 to 7 per session with
  yabridge on the same evening (tested by manub5)
- **wined3d**: a present of part of a child window with a copy swap effect reaches the screen.
  A Direct3D 9 swapchain with `D3DSWAPEFFECT_COPY` may present a rectangle and leave the rest of
  the window as it is. Wine sends such a present through the GDI blit, because a GL drawable
  does not keep its content over a swap, and the whole presents of the same swapchain through
  GL. For a child window the two do not meet: its GL frames are copied to the screen from its
  client window, and GDI output into it stays in a part of the window surface that is not put
  on screen. WPF with hardware rendering presents the first frame of a window as a whole and
  every later one as the rectangle that changed; hosted in a child window (a WinForms
  `ElementHost`, as the TFMS window of the vatSys plug-in Maestro) its content stood still
  until a resize (giang17/wine issue 40, wine-dev issue 733; setting `DisableHWAcceleration`
  under `HKCU\Software\Microsoft\Avalon.Graphics` was the way around it). Unmodified Wine
  11.0 and 12.0-rc2 do not show the partial presents of a child window either and show those
  of a top-level window one present late. Such a swapchain now keeps what it shows in a
  texture of the size of the client area: every present writes its rectangle there, and a
  partial present draws the whole texture into the drawable and swaps. With five presents
  (whole, two rectangles, a small rectangle, whole) into a child, an overlapped and a popup
  top-level window through an additional and the implicit swapchain, the screen equals
  Windows 10 in 30 of 30 rows for 24 before (unmodified Wine 12), on llvmpipe as x86_64 and
  i386 and on NVIDIA; a WPF rectangle in an `ElementHost` that changes colour every 700 ms
  shows 8 of 8 colours for 2. After a resize of the child without a new swapchain a partial
  present shows the whole back buffer until the next whole present. The d3d9 and d3d8 tests
  `visual`, `device` and `d3d9ex` fail at the same lines as before.
- **wined3d**: what the fork adds to the way a swapchain presents — always the GDI blit,
  the GL swap whatever the swap effect, premultiplied alpha, the topmost of the two
  composition layers of a window — is kept in fields of the swapchain and no longer in
  flags of its description. The description is the application's, and its flags are
  replaced with those of a later call. `wined3d_device_reset()` does that, which cleared
  the preference for the GL swap a top-level window gets: a Direct3D 9 device with
  `D3DSWAPEFFECT_FLIP` presented through GL until its first `Reset()` and through the GDI
  blit, which reads the frame back, after it. Of three presents before and three after a
  `Reset()` with unchanged parameters 0 and 3 took the GDI blit, now 0 and 0
  (`D3DSWAPEFFECT_DISCARD` and `D3DSWAPEFFECT_COPY`: 0 and 0 before and after). On the
  rolling branch upstream's `wined3d_swapchain_resize_buffers()` replaces the flags as
  well since Wine 11.14, and a composition swapchain lost all four with its first
  `ResizeBuffers()`: oeksound soothe3 kept the frame its editor opened with there (issue
  656). Each new upstream swapchain flag also took the bit of one of the fork's at a
  rebase. The functions dxgi calls are unchanged. The tests of two composition targets on
  one window and of a third-party subclass on a target window give the same lines as
  before (39 of 52 as Windows 10; six scenarios pass, 64- and 32-bit). Minimal Audio Current, Serum 2, Trinity, Hotline and EPROM - Memory Rites in
  REAPER 7.82 create their nine targets on nine windows; the first four draw their
  editors, and a screenshot of EPROM's editor is the same pixel for pixel as before
  (issue 657)
- **wined3d (Vulkan renderer)**: the SPIR-V vertex and fragment pipes carry `state_nop`
  entries for the 13 fixed-function render states that the stateblock turns into
  replacement shaders (`LIGHTING`, `FOGENABLE`, `SPECULARENABLE`, `COLORKEYENABLE`,
  `RANGEFOGENABLE`, `COLORVERTEX`, `LOCALVIEWER`, `NORMALIZENORMALS`, the four material
  sources, `VERTEXBLEND`), as upstream `d231cb2832a` added them to the GLSL pipes. Without
  them `validate_state_table()` printed 13 `err:d3d:validate_state_table … should have a
  representative` lines at every device creation with `renderer=vulkan` (65 at SynthEdit's
  start). Nothing changes in behaviour: the Vulkan context checks none of these states,
  and `d3d9_test stateblock` gives the same results before and after, 64- and 32-bit.
  Upstream 11.20 still prints the lines
- **wined3d**: a 32-bit process keeps up to 1 GiB of buffer memory persistently mapped
  instead of 128 MiB, and index buffers are suballocated like vertex and constant buffers.
  With 64 MiB allocator chunks the old limit held two chunks; from the third one on every
  buffer object was unmapped after use, and the next `WRITE_DISCARD` map from that chunk
  was mapped through the command stream and waited for it. A dynamic index buffer was not
  suballocated at all while `ARB_draw_indirect` is available, so each of its
  `WRITE_DISCARD` maps created a GL buffer through the command stream and waited for it.
  d2d1 writes the vertices and indices of every primitive that way. vatSys (PE32, SharpDX
  Direct2D) redraws its whole map after each `ResizeBuffers()`: 35 000–42 000 waits and
  8–10 s per redraw, the map frozen for about 65 s after a window drag; now 30 waits, the
  next frame of the map about 180 ms after `ResizeBuffers()` (median, 63 resizes), and
  idle waits on its render thread from 494 to under 20 per second. Before an indexed
  indirect draw the indices of a suballocated index buffer, or of one bound at an offset,
  are copied to the start of a scratch buffer, since `glDrawElementsIndirect()` takes no
  offset into the element array buffer; this also makes the index buffer offset of
  indirect draws work, which was ignored before (`d3d11_test`: the 14 `todo` checks of
  `test_index_buffer_offset` pass, 32- and 64-bit; the test now uses a dynamic index buffer
  at an offset, which fails 8 checks without the copy). Under the new WoW64 mode, which
  this branch is built in, `opengl32` keeps the Vulkan mapping of a buffer until the buffer
  is destroyed, so the higher limit costs no address space there; a 32-bit Wine or an
  old-WoW64 build pays up to 1 GiB of the 32-bit address space for it
- **wined3d**: the limit on persistently mapped buffer memory of a 32-bit process is not
  applied where unmapping a buffer frees no address space. Under the new WoW64 mode
  `opengl32` gives a buffer storage a Vulkan allocation mapped at a fixed address, or
  pinned memory, and keeps it in place until the buffer is destroyed; above 1 GiB wined3d
  still unmapped every buffer after use, which freed nothing, and each later
  `NO_OVERWRITE` map of it went through the command stream and waited for it. wined3d now
  maps and unmaps a small buffer once when the adapter is set up and looks whether its
  address is still committed afterwards; if it is, the limit is skipped. Mesa maps through
  client pointer ranges that an unmap can give back and keeps the limit. vatSys (PE32)
  with four map windows, each on a Direct3D 11 device of its own, has 20 to 22 allocator
  chunks of 64 MiB mapped (1280 to 1408 MiB), with and without the change. In 15 s with 30
  tracks, 20 937 maps were not accelerated and the threads waited 174 726 times for the
  command stream on `d2d1-dcomp-11.0`, now none and 209; on the 12.0-rc2 branch 20 891 and
  64 412, now none and 411. There the 95th percentile of the gaps between frames of the
  main map falls from 72 and 86 ms to 44 ms with 60 tracks and from 107 and 113 ms to 79
  and 83 ms with 100 (two runs each way) at the same frame rate; on `d2d1-dcomp-11.0` the
  frame times stay within the variation between runs. All through GLX (`UseEGL=N`), NVIDIA
  580.196.07 (issue 764)
- **wined3d**: the command stream flushes the GL context when it runs out of commands, on a
  device that presents through GDI. A GL driver holds what it is given until its buffer is
  full or a flush, a swap or a read asks for it; an application that issues a few hundred
  draws per frame between long stretches of its own work never fills that buffer, and the
  GPU started on the frame when the present read it back. The present then waited for the
  whole frame on the command stream thread, and for as long the X server got nothing
  through to the GPU: a put of a window surface, and every request of any client behind
  it, waited too. Minimal Audio Current's Direct2D editor in REAPER (a composition swap
  chain on a child window, about 141 draws per frame, NVIDIA): the download of a frame
  took 17.9 ms at the median, 1.1 ms of that for the transfer; all window surface puts of
  more than 3 ms (113 of 399 in 12 s) fell into a download and carried 88 % of the time
  spent in puts, up to 20 ms each where a put takes 0.5 ms otherwise. Now the download
  takes 1.0 ms, and over two runs of 30 s each way the editor runs at 16.6 and 17.0 frames
  per second for 15.0 and 15.1, the main thread is blocked 9.5 and 10.2 % of the time for
  18.6 and 19.0 % (waiting for the X server 3.0 and 3.2 % for 12.7 and 13.0 %), the
  command stream thread takes 8.7 and 8.9 % of a core for 19.1 and 19.4 % and the X server
  3.7 and 4.0 % for 14.3 and 14.4 %. KORG's Trinity, which takes the same present path and
  issues the draws of a frame without a pause, is unchanged at 66 frames per second. A
  swap chain that swaps is not flushed. `WINE_D3D_IDLE_FLUSH=0` turns it off (issue 634)
- **wined3d**: buffers that Direct3D 10 and 11 applications only write are created without
  `GL_CLIENT_STORAGE_BIT` on the NVIDIA driver, in 64-bit processes. With the flag a draw
  takes about 0.6 us more on the GPU for each vertex attribute that
  `glVertexAttribPointer()` has pointed into the buffer, and the vertices of Direct2D have
  up to nine of them; the command stream thread waits for that time when it reads the frame
  back for a GDI present. 1420 small text draws into a 64-bit HWND render target take 16.0 ms
  per frame for 24.3 ms (RTX 2000 Ada, driver 580.196.07); the same load in a 32-bit process
  takes 16.3 ms before and after. The memory stays in the system memory, but it is
  write-combined now, as dynamic buffers are on Windows: reading it with the CPU is slow.
  Buffers that can be read and devices below feature level 10, where wined3d may have to
  fetch the contents of a dynamic buffer, keep the flag, and so do 32-bit processes and other
  drivers. Checked in Studio Pro 8, Serum 2, with the d3d10core and d3d11 tests and with 60
  Direct2D pictures that are byte-identical. How much an application gains was not measured
  (issue 747)
- **wined3d**: releasing a swap chain detaches its front and back buffers and the GL
  contexts from it on the command stream thread, before it is destroyed. A context keeps a
  pointer to the swap chain it last drew to and takes it from the texture whenever it is
  acquired for a texture of another swap chain. The release drained the command stream and
  cleared the contexts on the application's thread; the command stream thread, idle from
  that moment, flushes the context (issue 634) and acquires it for its current render
  target, and when that was a back buffer of the swap chain being released, the context was
  attached to it again and read freed memory on every acquire from then on. Pro Tools
  2026.11 releases the swap chain of its splash screen right after drawing the last frame;
  with the splash drawn (issue 705, above) it ended during start in 4 of 10 runs with an
  access violation on the command stream thread, in none of 13 now. A program that releases
  200 swap chains, each right after a Direct2D draw that was not presented, left 96 to 97
  contexts on a freed swap chain per run, none in five runs now (64- and 32-bit); the dxgi,
  d2d1 and d3d9 device tests fail at the same lines as before (issue 705)
- **opengl32 (WoW64)**: the Vulkan mapping behind a persistently mappable GL buffer is kept
  for the lifetime of the buffer instead of being created and destroyed around every
  `glMapBufferRange()`/`glUnmapBuffer()` pair. 32-bit wined3d does not keep its buffer
  objects mapped (`wined3d_map_persistent()` is false on 32-bit), so every upload maps and
  unmaps the 64 MiB allocator chunk; on WoW64 each of these went through `vkMapMemory2KHR`
  (placed) and `vkUnmapMemory2KHR`, which the NVIDIA driver implements as two 64 MiB `mmap()`
  calls per cycle (`PROT_NONE` over the range to release it, `MAP_SHARED` on `/dev/nvidiactl` to
  map it again) plus control ioctls. vatSys (PE32, SharpDX Direct2D) made
  ~1000 such cycles per second, the `wined3d_cs` thread spent 85 % of its time in them, the
  radar map only appeared after a window move and zooming, resizing and the whole UI lagged
  by seconds (WineHQ bug 60354 reports the same for 32-bit games). With the mapping retained
  the chunk is mapped once: `mmap` 5760 → 206 and `ioctl` 17 861 → 2440 in a 3 s sample of
  the CS thread, and none of the remaining `mmap()` calls maps 64 MiB any more (the driver still
  opens `/dev/nvidiactl` for about 40 small mappings per second). The 32-bit reservation of the address
  range was already kept across unmaps, so this costs no additional address space; the
  retained mappings show up in the process RSS (13 chunks, ~830 MiB for vatSys). The
  `VkApplicationInfo` of the Vulkan instance that this path creates now carries the right
  `sType` and `apiVersion = VK_API_VERSION_1_0`; the loader no longer prints
  `VkInstanceCreateInfo::pApplicationInfo::apiVersion has value of 0` at every GL context
  creation. Mesa drivers were never affected (upstream MR 11579 adds a driver-side mapping
  extension for them); upstream 11.20 still re-creates the mapping on every cycle
- **wined3d (GDI present and pending repaints)**: a present that reaches the window through GDI
  no longer validates the window. It runs on the command stream thread, after the application
  has continued, so an `InvalidateRect()` issued in between lost its `WM_PAINT`. JUCE 8
  repaints only from `WM_PAINT` with Direct2D: Minimal Audio Current left its preset browser
  and its update popup on the screen after closing them and drew an opened popup only in part.
  Dirty rectangles beyond the sixteenth of a `Present1()` are merged into the last one instead
  of being dropped; JUCE 8 reports 18 per frame for an animated interface (issue 465)
- **wined3d (`Present1()` with a scroll rectangle)**: the area an application marks as scrolled
  is moved in the composition buffer before the dirty rectangles are copied over it. dxgi
  passed on only the dirty rectangles, and the kit list of Groove Agent 5, which redraws just
  the strip the scroll uncovers, stood still while its edges changed
- **wined3d (sRGB render target views)**: a view with an sRGB format encodes on every swap
  chain that keeps its back buffers, which leaves out only `SEQUENTIAL` ones with more than
  one. It worked with a single back buffer only; otherwise the application drew without the
  encoding, although `CreateRenderTargetView()` had reported success. The present blit no
  longer encodes a second time on a drawable with sRGB capability (after upstream merge request
  10567) (issue 203)
- **wined3d (empty scissor rectangle)**: a scissor rectangle with `right <= left` means that
  nothing is drawn. The negative width was passed to GL, which rejected the whole call, so the
  previous rectangle stayed in force. Fender Studio Pro 8 did this 7107 times in one run while
  a selection was dragged; none now
- **wined3d, dxgi (VirtualDJ)**: all DXGI factories of a process share one wined3d. Creating a
  factory initialised the adapters every time, 36 ms on llvmpipe and 60–480 ms on an NVIDIA
  card; VirtualDJ 2026 calls `CreateDXGIFactory1()` before every frame and now presents 300
  frames per second on Xvfb instead of 20. A `FLIP_SEQUENTIAL` swap chain whose back buffer has
  a format GDI cannot take, such as `R8G8B8A8_UNORM`, is presented through GL again; the fork
  sent it to the GDI blit, which drew nothing, and both VirtualDJ windows were black
- **dxgi (tooltips and composition windows)**: a small popup without owner or caption that
  presents through a composition swap chain is treated as a popup also when it is the first
  target of the process, and its `WM_PAINT` reaches the application. The tooltips of Groove
  Agent 5 turned black after about 200 ms, when a timer presented a back buffer they had never
  drawn; 24 of 24 keep their picture now. The hidden window of a composition swap chain is
  destroyed on the thread that owns it when another thread releases the swap chain; it used to
  stay behind (issue 149)
- **dcomp (surfaces under a surface root)**: the window of Cubase 15 is a tree of composition
  surfaces, and the application relies on what the documentation says about them.
  `IDCompositionSurface::Scroll()` moves the content (arrangement, ruler and track list came
  apart into bands when scrolled, issue 332); `IDCompositionVirtualSurface::Resize()` keeps it
  (the tool bar stayed black after the start, issue 329) and `Trim()` discards what lies
  outside its rectangles (issue 331). Surfaces below a surface root are read back and drawn at
  any depth, and a change in one of them is a reason to present: the playhead and the vertical
  scroll bar were missing (issues 330, 333, 334). A premultiplied root on a window with
  `WS_EX_NOREDIRECTIONBITMAP` shows what is behind the window where it is transparent, and a
  target on a child window is composed over the one of its ancestor; the splash had black
  corners and a black band in place of its progress bar (issue 335). A frame presented before
  `ShowWindow()` is restored on `WM_PAINT`; the tool bar of The Grand 3 stayed black until the
  pointer moved over it (issue 322)
- **dcomp (animations, `IDCompositionVisual3` and frame statistics)**: `CreateAnimation()`
  returned `E_NOTIMPL`, so an application set its final values at once. Animations of a
  visual's offset and opacity now run at about 60 steps per second, with cubic, sinusoidal,
  repeat and end segments; transforms and clips are not animated. Cubase 15 creates 130 of them
  per start (issue 364). `IDCompositionVisual3` provides opacity and visibility of a visual
  (issue 363). `GetFrameStatistics()` reports a frame clock with the refresh rate of the
  primary display instead of zeros; in 30 s of playback Cubase 15 waits for a commit 1828 times
  instead of 2994 (issue 358)
- **Backports from Wine 11.1 to 11.9** (34 upstream commits, the groundwork of the Direct2D
  changes and single fixes around it): `ID2D1PathGeometry::Stream()`, arcs approximated by
  Bézier segments with the right rotation, geometry groups that hold a path of their own,
  `GetGlyphRunWorldBounds()`, `ID2D1StrokeStyle1`, `Flush()` returning success, brush opacity
  clamped, NULL accepted as the input of an effect, and no reference on a layer that is
  recorded into a command list (d2d1); format conversion in the Vulkan blitter, the pixel
  format of the backup DC, and the raw flag for a resolve of Direct3D 10 and later (wined3d);
  font fallback and locale list (dwrite); time source and scrubbing in the audio renderer and
  the state of the session clock (mf); a division by zero (winealsa). In the devel branch they
  are part of the base
- **dcomp, wined3d**: a WebView2 view at rest no longer keeps the CPU busy. Chromium does not
  commit when a view has a new frame, so dcomp looks for one every 16 ms (at the earlier 100 ms
  every view ran at 10 frames per second, issue 164). Each of these ticks read the window back,
  hashed it and composed all leaves, only to find out that nothing had changed, and did so for
  completely covered views as well; a visible view with a hole in its clip was copied to the
  window every time. wined3d now numbers the finished frames of a swapchain leaf and announces
  each to the target window, which composes it at once. A tick compares the numbers, the placement
  and the clip first and ends there if they are the same. A visible view is still composed
  completely every 100 ms, to notice when the window has lost its content (issue 107). Power BI
  Desktop 2.158, five large views over each other, with the sample report at rest on 12.0-rc3, in percent
  of a core: the thread of the window 71 before and 9 now, Xorg 37 and 10, KWin 54 and 11, and
  the window is pixel-identical. In a WebView2 test window an animation of 3 s left out 4 or 5
  frames on 12.0-rc3 and 7 on 11.0 before and none now, and 30 of 30 single changes show the right
  picture as before. Trees with surfaces or composition textures are composed on every tick as before.
  `WINE_DCOMP_IDLE_GATE=0` turns the check off (issue 830)
- **dxgi**: the frame latency object of a composition swapchain follows the refresh rate. It was
  signalled as soon as `Present()` returned, whatever the sync interval, so a program that draws
  one frame per signal was not held back at all, while dcomp shows at most one frame per 15 ms.
  With a sync interval it is now signalled on the next refresh period boundary, the same one
  `IDXGIOutput::WaitForVBlank()` waits for; without one, at once as before. Windows 10 does the same,
  also for a swapchain that no visual shows (measured in a virtual machine). A test program on a
  child window, the way a plugin editor sits in its host, on NVIDIA at 60 Hz: 3017 frames per second
  and 109 % of a core before, 60 and 4 % now; on 12.0-rc3 2888 frames and 108 % before. The plugins
  tried in REAPER (Korg Trinity and Prophecy, Cymatics Hotline, OB-Xd) stay below that rate by
  themselves and draw as many frames as before. Reported and first fixed by Mark12870 for the
  Flatpak app Cabinet, where several JUCE 8 editors saturated the thread of one plugin host
  (Cabinet issue 55); the code here is separate. `GetFrameLatencyWaitableObject()` returns a new
  handle on each call, as on Windows: on 11.0 the object no longer worked once the application had
  closed its handle. On 12.0-rc3 the signal comes from the semaphore in wined3d, and the presents
  with which the fork repeats a picture no longer add a signal to it.
  `WINE_DXGI_COMPOSITION_PACING=0` turns the pacing off (issue 836)
- **wined3d**: a 32-bit process that runs out of address space no longer crashes when it maps a
  resource. wined3d maps the chunks that dynamic resources live in, 64 MiB each. When there was no
  address space for one, `Map()` returned `S_OK` with a NULL pointer, for buffers and textures
  alike, or an assertion ended the process. Now system memory is used, which takes the size of the
  resource only: for every map of a buffer, and for a `WRITE_DISCARD` map of a texture with a single
  sub-resource. Without memory for that either, `Map()` returns `E_OUTOFMEMORY`. Copies within
  wined3d check their mappings too. Once address space is released everything can be mapped again.
  Checked with a program that uses up the address space, on llvmpipe and on NVIDIA, including that
  the written data arrives; the Vulkan renderer was not tested. The failures of the d3d8, d3d9,
  d3d10core, d3d11 and ddraw7 tests are the same as before (issue 838)
- **dcomp**: the swapchain of another dxgi, DXVK in practice, is read from the buffer that holds
  its frame. It was always buffer 0. A present of a sequential swapchain rotates the buffers, and
  on Windows the frame is in the last one afterwards. DXVK 3.2.1 does that for a whole present,
  but leaves the frame one buffer earlier after a `Present1()` with dirty rectangles; a change for
  that is proposed in DXVK issue 6133. dcomp now finds out once per process what the DXVK at hand
  does, with a 16x16 swapchain on a device of its own, and reads the last buffer or buffer 0. Eight
  whole and partial presents of a test program on NVIDIA, 64-bit and 32-bit, right in the window
  with 2 and with 3 buffers: with DXVK 3.2.1 5 and 0, before and now, and with that change added to
  it 0 and 0 before, 8 and 8 now. So the window of SWAM Percussion Designer and PolySWAM, which
  showed the frame before the current one after a whole present, is only right with a DXVK that has
  the change. Korg Trinity, Evoke, Cymatics Hotline and EPROM in REAPER show no faults with it, and
  Trinity none with DXVK 3.2.1. The first `SetContent()` with such a swapchain takes 180 to 290 ms
  on NVIDIA. Swapchains of the builtin dxgi are not measured and not affected. Reported and
  analysed by GoranKovac (giang17/wine issue 61, issue 845)
