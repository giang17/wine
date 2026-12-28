# Upstream status of fork fixes

Defects in Wine code inherited from upstream that this fork fixes, with the
matching WineHQ bug report where one exists and the state of upstream Wine.
The list covers fixes that were checked against upstream; it is not complete.
PATCHES.md describes every change of the fork.

As of 2026-12-19: branch `d2d1-dcomp-11.0` at `50c169b9685`, upstream master
at `wine-12.0-rc3`.

None of the fork's own fixes is submitted to WineHQ: Wine's Clean-Room
Guidelines do not accept LLM-generated code, and this fork is developed with
LLM assistance (see the upstream section of the README). The page is
information for users of the fork, not a request to take the code upstream.

## Fixed upstream in the meantime

| Component | Defect | Fork commit | WineHQ bug | Upstream |
|---|---|---|---|---|
| crypt32 | Verifying a signature re-sorts the signed attributes, so a valid signature whose attributes are not in DER order fails; FL Studio 2026 does not start | `05965da7736` (backport of `a358d7ecf13`, replaces the fork's own fix) | [60273](https://bugs.winehq.org/show_bug.cgi?id=60273) | Wine 11.21, `a358d7ecf13` |
| msi | The saved string pool counts unused slots at its end, crosses 65535 entries and switches to 3-byte string references; the Kontakt 8 installer aborts | `89612d2640e` (backport of `fd1a09b8702`, replaces the fork's own fix) | [59056](https://bugs.winehq.org/show_bug.cgi?id=59056) | master after Wine 11.22, `fd1a09b8702` |
| ntdll | A debugger's break-in thread in a WoW64 process starts at a truncated 64-bit address | `aa300232981` (backport of `a9dd4878b14`, replaces the fork's own fix) | [59803](https://bugs.winehq.org/show_bug.cgi?id=59803) | Wine 11.22, `a9dd4878b14` |
| mf | The audio renderer never reports a completed scrub | `1cd7e8c5883` (backport of `324a7da836e`) | - | Wine 11.5, `324a7da836e` |
| d2d1 | Rounded rectangle `Simplify()` places the corner arcs wrongly | `a6976602e20` | - | Wine 11.23, `7de470a0b98` |
| winex11 | The opaque black X background shows while a client window leaves the screen (Ableton Live 12, Learn View) | `aa3b2b8cf5d`; the background itself is gone since `20978dc39c8` (backport of `73f7ca409a9`, with `04348d30122`, backport of `b591edd78a7`) | - | Wine 11.23, `73f7ca409a9` removes the background pixel |
| include | On i386, `IP_ADAPTER_INFO` is 648 bytes instead of 640 since `time_t` became 64-bit in Wine 11.19 | `028829b7497` | [60999](https://bugs.winehq.org/show_bug.cgi?id=60999) | Wine 12.0-rc3, `6dc61c2dda5` |
| ntdll | A guard page that begins exactly at the `StackBase` of a thread is handled as stack growth: its first access raises no `STATUS_GUARD_PAGE_VIOLATION` and `Tib.StackLimit` changes | `4f62346c9b9` (backport of `45d4eab6918`) | [60892](https://bugs.winehq.org/show_bug.cgi?id=60892) | Wine 12.0-rc3, `45d4eab6918` |
| bcrypt | `BCryptEncrypt()` with `BCRYPT_PAD_NONE` (raw RSA) returns `STATUS_NOT_IMPLEMENTED`; THE OVEN (Plugin Alliance) fails its signature check after the activation ("error code 7") | `7f8d72cb1b2` (own implementation; upstream came with the move of bcrypt to SymCrypt, too large to backport) | - | Wine 11.11, `b77b0a29b9e` |
| mmdevapi | `IAudioClient::IsFormatSupported()` returns `S_OK` in shared mode for any channel count with the Pulse driver; TONEX Modeler asks for 64 channels on a stereo input and cannot open it | `f72550b2dce` (backport of `9c554d2df99`, with ten more commits of Wine 11.3 to 11.6) | - | Wine 11.5, `9c554d2df99` |

## Open upstream

"Open" means the defect is still in upstream master: the fork's change applies
there, or, where it does not or upstream changed the functions involved since
`wine-11.0`, the upstream code was read.

| Component | Defect | Fork commit | WineHQ bug |
|---|---|---|---|
| d2d1 | `CombineWithGeometry()` is a stub, and anything drawn through its empty result is clipped away; a JUCE 8 component stops updating until a full repaint | `2e939c3e701`, `77b9f3cadc3`, `74cc53881df` | - |
| d2d1 | `ID2D1Geometry::Outline()` is a stub; Cubase 15 leaves the corners of its start-up splash transparent | `84bad3dff46` | - |
| d2d1 | Every cubic Bezier is approximated by a single quadratic; S-shaped curves are drawn as arcs | `0f42192d02e`, `c823f3c363f` | - |
| d2d1 | Bezier overlap resolution never ends for a control triangle with a non-finite area; the process runs out of memory | `2e075d515e1` | - |
| d2d1 | Triangulation vertices are compared without a total order; one NaN vertex can make the triangulation read from address zero, and Studio Pro 8 crashed at the end of its shutdown | `4331b70158d` | - |
| d2d1 | `PushAxisAlignedClip()` repeats its FIXME on every call (HALion Sonic 7) | `0f635c87cc0` | - |
| d2d1 | A bitmap larger than the device's texture limit cannot be created: `CreateBitmap()` and `CreateBitmapFromWicBitmap()` return `E_INVALIDARG` (Mesa: 16384 pixels); the filmstrips of Plugin Alliance plug-ins built on VSTGUI (226x22826) stay blank, and the knob faces of Synapse Audio's synthesizers in the WineHQ report are missing (35x20125) | `ea11e8a41a7`, `4f217562c86` | [52432](https://bugs.winehq.org/show_bug.cgi?id=52432) |
| d3d11 | `ResolveSubresource()`, `CopyResource()` and `GenerateMips()` dereference a NULL resource or view, which Windows 10 ignores; Guitar Rig 7 crashes at its start on llvmpipe | `4e14bac5ac2` | - |
| d3d11 | An 8xMSAA texture cannot be created on feature level 11_0 when the driver has only 4 samples (llvmpipe), although the feature level guarantees it; the window of Guitar Rig 7 is black | `d801c0bd735` | - |
| hidparse.sys | A report descriptor with 32 or more single usages in the first input, output or feature item is refused, and the HID device does not appear; preparsed data above 64 KiB is returned with its size cut off | `c90c048159d` | - |
| kernelbase | `GetFileVersionInfo()` reports the version of the builtin DLL for a native file of the same name in the system directory; Visual C++ packages overwrite newer files or keep older ones | `f18a12bd4d2` | - |
| rundll32, regsvr32 | No Windows version in the manifest: DLLs that run in them read 6.2 in a Windows 10 prefix; the setup of iLok License Support 6 stops with 1603 | `9bda20300a7` | [61131](https://bugs.winehq.org/show_bug.cgi?id=61131) |
| sechost, services | `QueryServiceConfig2()` fails for the failure actions of a service and `ChangeServiceConfig2()` drops them; WiX `util:ServiceConfig` aborts | `0d26ef8f3bd` | [45561](https://bugs.winehq.org/show_bug.cgi?id=45561) |
| sc | Errors and results go to Wine's debug output instead of the standard output, and `config` is missing; the setup of Avid Cloud Client Services 25.12 stands still for almost three minutes | `40dd297bcfc` | - |
| services | `ChangeServiceConfig()` without a list of dependencies removes the ones the service has | `471823bf09b` | - |
| virtdisk | `OpenVirtualDisk()` returns `ERROR_CALL_NOT_IMPLEMENTED`, `AttachVirtualDisk()` and `GetVirtualDiskPhysicalPath()` are stubs; an ISO image cannot be attached as a drive | `9c775434959`, `ec35340eac7` | - |
| dwrite | The glyph cache dies with its font face, and text layout creates a font face per run; resizing a SynthEdit window for 25 s: 111064 bitmap misses, 209 with the fix | `ad0a071cb29` | - |
| dwrite | The shared factory keeps only a weak reference to the system font collection, so every fetch rebuilds it (Pianoteq 9 through JUCE) | `924dbe3fdf7` | [56717](https://bugs.winehq.org/show_bug.cgi?id=56717) |
| dxgi | `IDXGIDevice2::EnqueueSetEvent()` is a stub; Chromium skips its wait for the GPU after the first present of a swap chain and writes a dump of about 112 MiB into the Crashpad folder of a WebView2 host | `8cc735e8869` | - |
| dxgi | `IDXGIOutput::WaitForVBlank()` returns E_NOTIMPL; JUCE 8 dispatches its repaints only after a successful call and never refreshes its window, and its VBlank thread checks its exit flag only then, so destroying the window waits forever | `0743742cde5`, `8649fee37e8`, `b06e67e1cb7` | [56799](https://bugs.winehq.org/show_bug.cgi?id=56799) |
| dwmapi | `DwmGetCompositionTimingInfo()` reports the last vblank instead of the upcoming one; Ableton Live 12 rejects every timing sample | `32f39163e25` | - |
| evr | The presenter loses its allocator notification when the output type is renegotiated; video stops while audio continues | `94ff059321a` | - |
| mf | The video renderer (EVR) never reports a completed scrub; Studio Pro 8 does not start playback after a position jump | `529d0045dab` | - |
| msi | A commit that changes the size of the string references writes only the tables loaded in the session; the rows of the others read back empty, without an error | `8ab1d7211b5` | - |
| msi | `DELETE` with a `WHERE` clause that selects several rows deletes other rows in their place; `b393e597b01` (Wine 11.17) corrected only the query without a `WHERE` clause | `9b18da3dc9c` | - |
| msvcp | Move construction and assignment of the standard stream classes are missing; Ableton Live's indexer aborts without a native VC runtime | `85ea78fad61` | - |
| msvcp | `msvcp100` to `msvcp140` do not export the `locale::id` objects of the money facets; the PACE wrapper of oeksound soothe3 stops with "Could not find imported function in specified DLL" | `a2204f1c70a` | [61000](https://bugs.winehq.org/show_bug.cgi?id=61000) |
| ntdll | `RtlWakeAddressSingle()` loses its wake-up when the waiter it goes to has been terminated; a released critical section stays unowned for 5 s (Studio Pro 8 at exit) | `4940adccac5` | - |
| ntdll | The first-fit walk in `find_free_block()` is linear; Dorico 6: 399 steps per call, 9.9 with the fix | `e55692cfad7` | - |
| ntdll | The DWARF decoder does not read the operand of `DW_CFA_GNU_args_size` and decodes the rest of the frame as nonsense; an exception through a C++ frame of a Winelib program (yabridge) overflows the stack | `8d2e41a959d` | [60350](https://bugs.winehq.org/show_bug.cgi?id=60350) |
| ntdll | The personality routine of a C++ frame in a Winelib module (`__gxx_personality_v0`) is called as an exception handler, and the dispatcher faults on its answer | `dc37c197a28` | - |
| ntdll | On Linux a read-only section view is a writable private mapping; mapped while mlockall(MCL_FUTURE) is in effect (WineASIO) it is filled with copies of its pages and stops following the section, the shared session memory of win32u included | `bd635115748` | - |
| opengl32, winex11 | The front buffer emulation of a single-buffered window copies from `GL_FRONT_LEFT` after the swap, which Mesa cannot read for an EGL window; the picture is erased and the window black after `SwapBuffers()` | `ffb462280f1` | - |
| opengl32 | The same copy is limited by the scissor test of the application, and `SwapBuffers()` is not followed by one; where a driver swaps two buffers in turn, every other frame of a window that adds to its picture is missing | `d7b6eeba676` | - |
| dwrite | The loader lists and the fontface cache of a factory are not thread-safe, and FreeType faces are created and destroyed without a lock; threads that load fonts at the same time crash or loop forever | `21a89acbd5a`, `1dbec5e6cf4` | [61059](https://bugs.winehq.org/show_bug.cgi?id=61059) |
| dwrite | The glyph bitmap cache does not distinguish aliased from antialiased bitmaps; the second one is squashed or garbled, and the heap is overwritten | `7df322f8c27` | [60985](https://bugs.winehq.org/show_bug.cgi?id=60985) |
| msxml3 (libxml2) | A schema in which a type derived by extension repeats an attribute of its base with the same type definition is rejected, `XMLSchemaCache::add()` returns `E_FAIL`; MSXML 6 accepts it | `8e5c119ad29` | [61117](https://bugs.winehq.org/show_bug.cgi?id=61117) |
| msxml3 (libxml2) | A schema with an `xs:include` whose document cannot be found is rejected; MSXML 6 ignores the include and fails only if a component is missing | `35e13307a14` | - |
| msxml3 | A second `XMLSchemaCache60::add()` for a namespace replaces the first document, MSXML 6 combines them; `validate()` is a stub, and scripts cannot set `validateOnLoad` (`DISP_E_MEMBERNOTFOUND`) | `b31d636ed82`, `9ad390f537f` | - |
| msxml3 | `SAXXMLReader60` refuses the property `schemas` and the feature `schema-validation`; saved projects of TX16Wx come back empty (the commit accepts both, it does not validate) | `2050a0893b0` | - |
| iphlpapi | `GetAdaptersInfo()` reports an estimated buffer size; Nuendo 15's ADR API network setup fails | `ef6039d796a` | - |
| server | The pointer stays invisible after `ShowCursor(TRUE)` when a null cursor was set while it was hidden (WebView2 sliders) | `bd76fa41cc6` | - |
| server | A top-level surface flush paints over child windows of another process; single black frames over embedded WebView2 and CEF views | `74639e37b06` | - |
| server | `AttachThreadInput()` drops the capture and the pending hardware messages; a JUCE button reacts only to every second click | `ba42cb8b820` | - |
| server, win32u | The desktop loses its foreground input when the foreground thread is attached to another thread's input (`AttachThreadInput()`, cross-thread child window) or detached from it: `GetForegroundWindow()` returns NULL while the thread keeps its active window (Ableton Live 12 on Xwayland: knobs run across their range) | `c8266e924b8` | - |
| server, win32u | `SetFocus()` in a thread without an active window always takes the foreground from another thread of the process; Windows leaves it with a thread that confirmed it (`SetActiveWindow()`, `SetForegroundWindow()`, a click) unless the caller has not taken the foreground before | `7a3d8d3a239` | - |
| server, win32u | `SetActiveWindow()` of a thread that does not hold the foreground never makes its window the foreground window; Windows lets it take the foreground from another thread of the process under the same rule as for `SetFocus()` | `58b2e215c5f` | - |
| winex11 | The thread of the foreground window takes the active window of the window manager for the foreground whenever the two differ and it has no activation request of its own pending; an activation that an attached thread requested for one of its windows (`SetFocus()`, `SetActiveWindow()`) is taken back before the window manager has answered, and the two threads request the two windows in turn (the comparison is the same in `wine-12.0-rc3`; measured in the fork, an upstream build loses the foreground at the `AttachThreadInput()` before, see the row on it above) | `28ec2152178` | - |
| server, ntdll | The file of a Unix socket, created by a Unix program, cannot be deleted, renamed, opened or have its attributes read: `DeleteFile()` fails with `ERROR_NO_SUCH_DEVICE`, `GetFileAttributes()` with `ERROR_INVALID_PARAMETER`, and `rd /s /q` prints "Success." and leaves the directory | `a40081bc4f9`, `27b36083e0f`, `0d91a0ec900` | [61007](https://bugs.winehq.org/show_bug.cgi?id=61007) |
| uianimation | `UIAnimationManager2` and `UIAnimationTransitionLibrary2` are missing; Studio Pro 8 and Studio One 6.6 and later do not start | `a4e09a0e012` | [59824](https://bugs.winehq.org/show_bug.cgi?id=59824) |
| win32u | 32-bpp menu item bitmaps are drawn without their alpha channel; transparent pixels come out black | `90ce004991f` | [59756](https://bugs.winehq.org/show_bug.cgi?id=59756), [58290](https://bugs.winehq.org/show_bug.cgi?id=58290): same symptom, cause not checked |
| win32u | A DC fetched between setting a pixel format and the server update draws into a surface that is clipped away; nothing it paints appears (SynthEdit) | `f23204942c5`, `33d23685e49`, `f2ef136f6ab` | - |
| win32u | Window-manager geometry that arrives together with a maximize is dropped; drawing and hit testing are offset | `c4868e373a1` | - |
| win32u | `WM_UAHMEASUREMENUITEM` and `WM_UAHDRAWMENU*` are never sent; the Ableton Live 12 main window grows | `c06e05bad30`, `9b800ea262f` | [57955](https://bugs.winehq.org/show_bug.cgi?id=57955) |
| win32u | `ShowWindowAsync()` returns the previous visibility for a window of the calling thread, FALSE for a hidden one that it shows; Waves Flow Motion takes it for a failure and crashes its host when its editor opens | `ad805c66719` | [61001](https://bugs.winehq.org/show_bug.cgi?id=61001) |
| win32u | `GetTextMetrics()` divides by a text height of 0 and ends the process for a font with a cell much higher than its em, created in a small size with a width (Emmentaler-Brace) | `c016f282c40` | - |
| win32u | `lfHeight` 0 gives an outline font with a cell height of 16 pixels, Windows 10 one with an em height of 16; `lfWidth` is ignored with it | `846b2b693fe` | - |
| win32u | A font height that scales to less than a pixel selects the default size, the text is 16 instead of 2 pixels high | `61d7b815a98` | - |
| wined3d | A present rotates the back buffers without copying the frame back; an application that draws incrementally gets an older frame (Studio Pro 8 alternates between two frames) | `7070fef6397` | - |
| wined3d | Every `D3D11_MAP_WRITE_NO_OVERWRITE` map of a dynamic buffer replaces its buffer object with itself and sets up the buffer textures of its views again; a draw that reads the buffer takes 13 us instead of 0.8 us (NVIDIA) | `97591a981b5` | [61029](https://bugs.winehq.org/show_bug.cgi?id=61029) |
| winex11 | Every captionless popup with `WS_SYSMENU` is managed by the window manager, also a tool window shown without activation; with focus follows mouse the window manager focuses a JUCE (up to 8.0.1) popup menu as the pointer crosses it, and a plug-in menu in a host frame closes when the pointer leaves it | `c60045ca447` | - |
| winex11 | A `_NET_WM_STATE` request the window manager ignores blocks every later state and configuration update (KWin, Ableton Live 12 leaving fullscreen) | `b377aff406b` | - |
| winex11 | A fullscreen position the window manager has already applied is not taken over; drawing and hit testing are offset (Ableton Live 12 menu bar) | `f8c735f42dd` | - |
| winex11 | A process starting while the virtual desktop is created ends up outside of it | `0cafb0c7120` | - |
| winex11 | A full-screen popup shown with `SW_SHOWNOACTIVATE` is activated, its owner loses the activation; Windows 10 leaves it with the owner | `7ad3727b3cb` | - |
| winex11 | An offscreen EGL swap is presented before it has completed; Studio Pro 8's Studio Assistant popup comes up black | `e8ed3cc4c61` | [60555](https://bugs.winehq.org/show_bug.cgi?id=60555) |
| winex11 | The attribute list with `EGL_GL_COLORSPACE_SRGB` for an sRGB pixel format is built but NULL is passed to `eglCreateWindowSurface()`; the default framebuffer reports `GL_LINEAR` as its color encoding (NVIDIA) | `2e216948ec1` | - |
| winex11 | GL rendering into a hidden top-level has no backing store; reading it back returns stale content (HALion Sonic, Anima 3D view) | `6989d99b9fa` | - |
| winex11 | A tablet that is gone before its button event is read ends the process with `XI_BadDevice` | `53d850d11db` | - |
| winex11 | Since Wine 11.17 the button mapping of the device the pointer switched to is read by opening and closing it: a device that is gone ends the process with `XI_BadDevice`, and the close deletes wintab's event selection, so the pen is silent after the mouse was used | `e71fad28b66` (devel branch; 11.0 does not have the code) | [59772](https://bugs.winehq.org/show_bug.cgi?id=59772) (the silent pen, reported for wine-staging) |
| winex11, win32u | A `SetWindowPos()` between the window manager's restore of a minimized window and the state change posted for it minimizes the window again; a disabled window, which stays minimized, is left mapped in NormalState | `f31fb7fba1e` | - |
| winex11, server | `ClipCursor()` has no effect on the X pointer in a window embedded into another X client, which does not have the X focus; `WM_INPUT` reports no motion (Wine 11.0: each delta contains all the motion before it). Plug-in knobs through yabridge (Sweet Audio Scintillate) | `2d60c729af3` | - |
| winealsa | System exclusive input that arrives while the application has no buffer queued is dropped; FM-Alive DX Manager receives Yamaha DX11 voice banks short and its Patch Viewer never finishes | `c3b7c790f2b` | - |
| server, user32, explorer | `AllowSetForegroundWindow()` is a stub that returns TRUE while the server refuses `SetForegroundWindow()` to a process whose last input is older than that of the foreground; the owner of a notification icon cannot take the foreground after a click on its icon once another process had input, and a tray menu that checks the result does not open (Electron) | `b61e64b5471`, `38bc05e70c3` | - |
| winmm, winealsa | MIDI devices connected after start-up are not enumerated | `280603c82e0`, `e1e936d1843`, `d07446559cb` | - |
