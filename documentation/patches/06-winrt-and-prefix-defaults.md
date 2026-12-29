# WinRT classes and prefix defaults (wine.inf)

Part of [PATCHES.md](../../PATCHES.md): the changes of this branch to these parts of Wine, one entry
each. *Above* and *below* refer to this file.

- **winecfg (ProductName as in wine.inf)**: choosing a Windows version in winecfg wrote
  `ProductName` under `HKLM\Software\Microsoft\Windows NT\CurrentVersion` as
  `Microsoft Windows 10`, while wine.inf installs `Windows 10 Pro` and Windows 10 itself has
  no "Microsoft" prefix there (`Windows 10 Education`, measured on 22H2; the prefixed form is
  the WMI caption). Steinberg's setup bootstrapper (SetupBootstrapper 3.14.0.6526, shipped
  with Cubase 13.0.55 and MediaBay 1.3.100) gets Windows 8 from `Environment.OSVersion` (no `supportedOS` in its
  manifest) and lifts that to Windows 10 only if `ProductName` starts with "Windows 10" —
  so in a prefix whose version had been set in winecfg it rejected the operating system.
  winecfg now writes the wine.inf value for Windows 10 and no prefix from Vista on
  (Windows 7, Windows 8.1, Windows 11); Windows XP and 2000 keep it. A prefix that already
  carries the old value needs the version set once more in winecfg
- **wine.inf, winecfg (DisplayVersion, ReleaseId)**: `HKLM\Software\Microsoft\Windows
  NT\CurrentVersion` had neither value. Windows 10 22H2 (19045.6456) has `DisplayVersion`
  = `22H2` and `ReleaseId` = `2009`, both `REG_SZ`, in the 64-bit and the 32-bit view.
  wine.inf installs the two values (backport of f923f455557 from Proton, Paul Gofman, with
  `22H2` in place of Proton's `21H1` to go with build 19045), and winecfg writes them when
  the Windows version is changed: `22H2`/`2009` for Windows 10, `21H2`/`2009` for Windows 11
  (after public reports, not measured), none for the other versions. SoundFlow 6.2.4,
  which Pro Tools 2026.11 starts, asks for `DisplayVersion` through PowerShell
  (`Get-ItemProperty ... | Select-Object -ExpandProperty 'DisplayVersion'`) for a version
  text; the call now prints `22H2` like on Windows instead of failing. An existing prefix
  gets the values with its next update; in a prefix set to a version older than Windows 10
  that update adds them as well (as it does with `UBR`), until the version is set once more
  in winecfg (issue 718)
- **wintypes**: `RoResolveNamespace()` looks up the `.winmd` files in `system32\WinMetadata`
  (backport of 5542cd8541f and 03d18c456aa from Wine 11.19, with their tests). The stub
  returned `RO_E_METADATA_NAME_NOT_FOUND` for every namespace, and the .NET Framework resolves
  a Windows Runtime type through this call: Power BI Desktop 2.158 stopped at start-up with
  `Could not find Windows Runtime type 'Windows.Storage.StorageFile'` (WineHQ bug 57410, an
  empty main window and a 2x2 "Something went wrong" dialog). `StorageFile` resolves; the
  start then failed on `Windows.Storage.Streams.IInputStreamReference`, which no installed
  `.winmd` defined — the next entry
- **windows.*.winmd (widl, include)**: eight more Windows Runtime metadata files are generated
  and installed — Windows.Foundation, Windows.Foundation.Collections,
  Windows.Foundation.Metadata, Windows.Storage.Streams, Windows.Storage.FileProperties,
  Windows.Networking.Connectivity, Windows.UI.Core and Windows.UI.Xaml.Interop — and
  `windows.storage.fileproperties.idl` carries the content property classes (backport of
  13289668fd1 from Wine 11.11). widl writes only the types of one IDL into its `.winmd`, so of
  the Windows.* types the ten installed files refer to, 37 were defined in none of them; with
  eighteen files the set holds 381 type definitions instead of 202, and 31 references stay
  open (parameterized interfaces, which widl does not write, the Windows.Foundation.Metadata
  attribute classes, `EventRegistrationToken`, `AsyncStatus`, `Windows.UI.Input.PointerPoint`).
  widl itself needed three fixes to produce the files: the class column of the MethodImpl
  table was written with the index width of the table that the class index happened to name
  (backport of 8b963e98fe4 from Wine 11.17; `windows.networking.connectivity.winmd` had four
  rows 8 bytes wide and every table after them shifted), the contract attribute of a method
  is taken from the class (an interface without one crashed widl on `windows.foundation.idl`;
  from Tao Wen's change for Power BI Desktop, taowen/wine f2ca524b98f), and a property with a
  setter only is registered on the setter, as midlrt does (`ICoreWindow2.PointerPosition`
  crashed widl on `windows.ui.core.idl`). Power BI Desktop 2.158 resolves
  `Windows.Storage.StorageFile`, `Windows.Storage.FileProperties.StorageItemContentProperties`
  and `Windows.Foundation.Metadata.ApiInformation` from these files and starts without the
  `.winmd` of a Windows installation (measured on the devel branch, whose local NTLM sign-in
  it also needs); `Windows.System.Launcher` and `IStorageItemProperties` are still defined in
  no IDL
- **windows.security.authentication.web.core**: WebAuthenticationCoreManager
  implementation, for applications that probe the WinRT web-account API on startup
- **wpnapps**: `Windows.UI.Notifications.ToastNotificationManager` and `ToastNotification` as
  stubs (backport of the module from Wine 11.20 to 11.23: a3b13e4119a, 59416cf5848,
  1ffc0ab69ef, 843145ff044, 550275d7029, f343ca6085b, 6845d758102 and 35ac2ef6bc9, with its
  tests and `notificationactivationcallback.idl`, ef09b8f635f). Without the class
  `RoGetActivationFactory()` failed, and Pro Tools 2026.11 does not check that result: on
  every quit `DFW.dll` called `CreateToastNotifierWithId()` through the NULL factory, and
  Pro Tools ended with an access violation and its crash reporter (15 of 15 quits). With
  the stub notifier it quits in 2 s without a fault, 3 of 3. An existing prefix gets the two
  classes registered with its next update (issue 706)
- **windows.globalization**: `Windows.Globalization.Calendar` for the Gregorian calendar —
  every `ICalendar` field, `Add*` and `*AsString` method with 12- and 24-hour clocks, both
  factory interfaces and `ITimeZoneOnCalendar` with IANA time zone ids, mapped through the
  CLDR table onto the Windows time zone rules. The conformance test holds the behaviour
  measured on Windows 10: range 0001–9999 in local time, the day clamped when a month or
  year changes, daylight-saving gaps rejected by `put_Hour()` but skipped by `AddDays()`,
  and the current offset kept in a repeated hour. Other calendar systems return
  `E_NOTIMPL`, and time zone names come from the Windows time zone data instead of ICU
  ("W. Europe Daylight Time", "GMT+2"). Cubase 13 and 15 construct one in `headtracking.dll`
  at load time
- **No visual style by default (wine.inf)**: upstream activates the Light theme in every
  new prefix. This branch creates new prefixes with `ThemeActive=0`: the classic look with
  the win32u default colours (button face, menu and scroll bar 212 208 200), which is what
  Reaper's own dialogs look like on Linux. The theme stays installed and can be switched on
  in winecfg — see the note on the visual style above
- **Direct2D for JUCE 8.0.13+ (ntdll, wine.inf)**: JUCE 8.0.13 and later pick their
  renderer with `GetProcAddress(GetModuleHandleA("ntdll"), "wine_get_version") != nullptr`
  and fall back to GDI whenever that succeeds, which bypasses this entire stack — a JUCE
  plugin then never creates a device context and never gets a composition swapchain. This
  branch hides that one export inside the plug-in hosts, so those plugins take the Direct2D
  path again. **On by default for the DAWs listed in `wine.inf`**, off elsewhere — see the
  note above
- **OpenGL through GLX for vatSys (wine.inf)**: through EGL the NVIDIA driver serialises the
  OpenGL calls that touch an object (`glBindBufferBase`, `glDrawArrays` and others) over all
  threads of a process, shared contexts or not; through GLX they wait far less. A test
  without Wine made 7.4 M `glBindBufferBase` calls per second with one thread and 0.11 to 0.12 M
  per thread with four through EGL, on NVIDIA 580.196.07 and 620.73.04 alike (NVIDIA/egl-x11
  issue 53: the lock is in the driver, no change announced). vatSys draws each map window on
  a thread of its own with a Direct3D 11 device of its own; with traffic in four map windows
  all of them fall to 8.7 to 8.9 frames per second through EGL and run at 51.6 to 58.4
  through GLX, 58.2 with DXVK (issue 764). `wine.inf` (section `[GlxApps]`) therefore sets
  `UseEGL=N` under `HKCU\Software\Wine\AppDefaults\vatSys.exe\X11 Driver`; a value that is
  already set is kept, and `Y` brings EGL back. On an RTX 3080 (NVIDIA 620.85.2, Xwayland)
  vatSys ran through GLX for 450 s with the main map, a TCU and a ground window at 55.5 to
  59.0 frames per second per 30 s, the zoom tool included (giang17/wine issue 46). On Mesa
  (llvmpipe on Xvfb) both ways give the same picture and, with four map windows, the same
  rates (main map 54.9 and 55.7 through GLX, 53.1 through EGL, the others 57.2 to 58.7);
  with the main map alone GLX ran at 143 and 148 frames per second against 59.8 through EGL:
  the GLX path waits until the swap is done, which on Xvfb is at once, while the EGL path
  waits for the next frame itself (read from the code). Real Mesa hardware was not
  measured. Plug-in hosts keep EGL: REAPER with the editors of two JUCE plug-ins gave the
  same frame rates both ways and took more CPU through GLX (issue 764)
