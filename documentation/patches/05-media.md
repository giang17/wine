# Video and Media Foundation

Part of [PATCHES.md](../../PATCHES.md): the changes of this branch to these parts of Wine, one entry
each. *Above* and *below* refer to this file.

- **Media Foundation video playback (mf, evr, winegstreamer)**: playing and scrubbing
  video on a DAW timeline exercises paths a straight play-to-the-end never reaches. The
  session asked for a new sample on *every* call of its delivery routine instead of one at
  a time, so a topology rebuild produced 5155 requests in one second and the samples piled
  up on a transform input that was not consuming yet, until the picture stopped; sample
  requests now run on a work queue of their own per stream. The renderer accepts samples
  that arrive while paused, the presenter reinstalls its allocator notification after an
  output type renegotiation and no longer pulls mixer output through a NULL mixer pointer
  during teardown, and the session is told when a scrub has been carried out. Together
  these fix seeking, looping, timeline jumps, playback stalling after 20-35 seconds,
  stuttering after a large seek, and a black picture after a window toggle in Fender
  Studio Pro 8. A presentation clock whose time source is replaced while it runs starts
  the new source at its current time, as Windows does (measured on Windows 10): Studio
  Pro installs its own time source right after each session start, and the video stayed
  black from the clip start on and after a loop wrap because that source was never started.
  The presenter rounds the wait for a sample that is not due yet up to whole milliseconds
  instead of down: a remainder under 1 ms became a zero wait, and it examined the same
  sample again and again until the clock moved on (18 000-181 000 passes for about 300
  frames of a 30 fps clip, 2 500-7 700 with the change, frame rate unchanged)
- **Source reader row order (mfreadwrite)**: with advanced video processing enabled, the
  source reader converts through the video processor MFT, which emits bottom-up RGB
  whenever its output type leaves `MF_MT_DEFAULT_STRIDE` open — correct for the standalone
  MFT, measured on Windows — while the reader's caller gets top-down samples from native
  and a media type without the stride, so it cannot learn otherwise. Fender Studio Pro 8's
  timeline thumbnails came out upside down. The reader now hands the processor a copy of
  the output type with the stride pinned, which the processor keeps for every later
  re-creation of its conversion pipeline (a stream change upstream, a new input type set
  through the exposed transform), and strips the stride again from the type it reports.
  The earlier form of this fix pinned the stride only for the duration of the
  `SetOutputType()` call, so the first re-negotiation fell back to bottom-up; a test now
  drives both re-negotiations through a decoder-plus-processor chain and checks the row
  order of the delivered samples (4 failures before, 0 after; the suite is otherwise
  unchanged at 3062 tests, 219 todo)
- **Video players that drive the H.264 decoder themselves (wined3d, d3d11, d2d1,
  winegstreamer)**: Cubase 15 does not render video through the EVR. It drives the H.264
  decoder MFT directly: it enumerates it, hands it a DXGI device manager, receives NV12
  Direct3D 11 textures, reads each frame back and draws it through a Direct2D effect of
  its own with a YCbCr-to-RGB pixel shader. Four things were missing for that: wined3d
  could allocate planar NV12 textures only in its Vulkan renderer (the OpenGL renderer now
  keeps one texture per plane and creates plane views on them); `CheckFormatSupport`
  never reported `D3D11_FORMAT_SUPPORT_CPU_LOCKABLE`, and the application polls that bit
  and does not upload a frame without it; `ID2D1DeviceContext::DrawImage` dropped every
  custom effect with "Unhandled effect" (effects with a single draw transform and bitmap
  inputs are now drawn through the application's pixel shader); and the decoder's pool of
  ten D3D samples ran empty, because the player decodes about twelve frames ahead and
  holds the sample of every frame in that window until it has been shown — thirteen at a
  time, fifteen around a restart (the pool now grows to 32 on demand). The decoder also
  returned every frame four inputs late: one held by `h264parse` until the next access
  unit starts, two kept by `nvh264dec` to pipeline decoding against display because the
  transform answered the latency query as not live, one by the DPB bookkeeping of
  GStreamer's H.264 decoder base class. The transform now reports itself as live, which
  drops the two pipelining frames and with them the decoder restart the player performed
  at every keyframe, where the picture went black for 0.7 s. Where neither NVDEC nor
  VA-API serves the H.264 MFT and gst-libav's `avdec_h264` decodes instead, the live
  answer also makes libav choose slice threading over frame threading, which returned the
  first frame seventeen inputs late with the sixteen threads Wine allows it; a single-slice
  stream then decodes on one thread (11 ms per 4K frame on a 16-thread desktop, still real
  time at 30 fps). The video window shows the picture in stop and play
- **ProRes video in Cubase and Nuendo (d2d1 bitmap formats)**: Steinberg decodes ProRes with
  its own `VideoCodec-Apple-ProRes.dll` on the CPU, uploads the v210 output into an
  `R10G10B10A2_UNORM` texture and converts it with a one-input Direct2D custom effect. At
  start-up the video engine asks `ID2D1DeviceContext::IsDxgiFormatSupported()` for the whole
  DXGI range and builds that path only when the 10-bit format gets a yes. Wine answered from
  a table of seven bitmap formats; Windows 10 accepts fifteen (measured for every format and
  alpha mode, with and without `D2D1_BITMAP_OPTIONS_TARGET`, in both architectures, test
  `test_dxgi_format_support`): `R10G10B10A2_UNORM`, `R8_UNORM`, `R8G8_UNORM` and
  `BC1`/`BC2`/`BC3_UNORM` are bitmap formats but not target formats, and `B8G8R8X8_UNORM` is
  not a target format either. With the no, the engine decoded the first frame of the Nuendo 15
  demo clip four times, dropped it and never asked for another: the player stayed black (the
  clip itself opens with eight seconds of black, so the first frame is not the evidence —
  the file position of the `.mov` handle during playback is). With the table from this
  branch the clip plays in Nuendo 15 and in Cubase 15, which ships the same codec
- **winegstreamer**: GStreamer plugins are loaded through its plugin scanner helper again
  instead of inside the application. Initialization has passed `--gst-disable-registry-fork`
  since 2010. The helper is a separate `gst-plugin-scanner` process started with fork and
  exec; with it disabled, every plugin whose file changed since the registry cache was
  written is loaded in-process by the first GStreamer user after a package update. Loading a plugin runs its class
  registration, and that is not free: the `openni2` plugin from gst-plugins-bad calls
  `openni::OpenNI::initialize()`, whose PrimeSense driver starts a thread that waits with
  `select()`. A process holding more than 1024 descriptors — Cubase 15 does once its video
  engine runs on `nvcodec` — then dies in glibc's `FD_SET` check with
  `bit out of range 0 - FD_SETSIZE`. With the helper, the plugin loads in the scanner, a
  crash there blacklists the plugin, and the application never sees it (measured with a
  forced full rescan: media source created, two streams, where the same run aborted before)
- **winegstreamer (caps of a decoder)**: no raw format is derived from the caps of a pad before
  the first frame has fixed them. The result was the same, but every video that was loaded
  printed a critical GStreamer assertion
