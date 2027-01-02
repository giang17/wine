# Runtime and system libraries (ntdll, sockets, C runtime, COM, crypto)

Part of [PATCHES.md](../../PATCHES.md): the changes of this branch to these parts of Wine, one entry
each. *Above* and *below* refer to this file.

- **msxml3**: the SAX writer (`MXXMLWriter`) accepts `putDocumentLocator()`, and with indentation
  enabled it no longer writes a newline before the first element or indents the end tag of an
  element with text, which changed the text content (backport of 7981b37f728 from Wine 11.4 and
  of 138e23626e3 and 75b3d038b58 from Wine 11.11). The Analysis Services engine of Power BI
  Desktop (`msmdsrv.exe` 17.0) rewrites its `msmdsrv.ini` through `SAXXMLReader` into an
  indenting `MXXMLWriter`: the `E_NOTIMPL` from `putDocumentLocator()` aborted the parse and the
  engine exited before it opened its port, and with the old indentation `<Port>0</Port>` came
  back as `0` followed by a line break and a tab, so the next start rejected the file
  (`msmdsrv_Failed_ini.bak`). The engine now starts and listens; the next stop was
  `ImpersonateAnonymousToken()` (ntdll, below)
- **ntdll (process exit watchdog)**: a process whose `exit()` did not finish within 31/64 s was
  SIGKILLed by the wineserver, exit status 137 instead of what the application returned, output
  complete. Measured with `d2d1_curve_edge_aa.exe` on `:99` (llvmpipe): 27 of 170 runs.
  `ExitProcess()` has the server kill the other threads with SIGQUIT; in those runs the signal
  hit the wined3d CS thread inside `_int_free()` with the lock of its glibc malloc arena taken
  (it was deleting GL shader programs: Mesa `st_release_variants()` → `ralloc_free()`), its
  `pthread_exit()` ran the TLS destructors, the one of `libEGL_nvidia` called `free()` on the
  same arena and blocked for good, and the main thread's `exit()` blocked in Mesa's
  `builtin_builder` destructor, freeing a chunk of that arena as well. The Unix exit path now
  arms a 300 ms watchdog before `exit()` (SIGALRM, `_exit()` with the process's own status):
  40 of 40 runs end with status 0, the hung ones 300 ms after the hang starts instead of 480 ms
  later by SIGKILL. `WINE_EXIT_WATCHDOG_MS` sets the time, 0 restores the old behaviour (3 of
  20 runs with status 137). The deadlock itself, between glibc's arena lock, Mesa's destructors
  and the asynchronous thread kill, is not resolved; the kernel32 process tests fail at the
  same places with and without the watchdog (issue 574)
- **ntdll (threads end before exit())**: with the NVIDIA driver a program that had used Direct2D,
  Direct3D or OpenGL sometimes ended with `Fatal glibc error: pthread_mutex_lock.c:460
  (__pthread_mutex_lock_full): assertion failed: robust || (oldval & FUTEX_OWNER_DIED) == 0`
  as its last line in the terminal. Seen with Pianoteq 9 standalone, reproduced with
  `d2d1_curve_edge_aa.exe`: 7 of 75 runs, 10 of 60 with unmodified Wine 11.0, 0 of 75 with Mesa's
  EGL instead of NVIDIA's; the output of the program was complete and its exit status 0.
  `ExitProcess()` ends the wined3d CS thread, whose `pthread_exit()` runs the TLS destructor of
  `libEGL_nvidia`; that releases the GL context while the main thread is already in the exit
  handler of the same driver, waiting for a lock both of them take. The Unix exit path now waits
  until the threads it had killed are gone before it calls `exit()`, at most 150 ms and within
  the time of the watchdog above: 0 of 159 runs, and 0 of 162 on Wine 12.0-rc3 (5 of 75 there
  without the change). The wait takes about 20 ms in the median; a thread that blocks itself for
  good (7 of the 159) is left to the watchdog (issue 818)
- **ntdll**: `NtImpersonateAnonymousToken()` lets the thread impersonate a new token for the
  anonymous logon SID (S-1-5-7) at `SecurityImpersonation` level, without privileges, as
  measured on Windows 10 19045; the stub returned `STATUS_NOT_IMPLEMENTED`, also upstream as of
  Wine 11.20. Windows lists only the untrusted mandatory label as group and uses logon session
  `0x3e6`; here the anonymous logon SID is the only group, because the server takes the primary
  group from the group list. The Analysis Services engine of Power BI Desktop calls
  `ImpersonateAnonymousToken()` right after `listen()` and stopped with "Invalid function"; it
  now keeps listening and writes its port file
- **mshtml**: `IHTMLTextAreaElement::disabled` is implemented (backport of f4880b7ee65 from
  Wine 11.12, with its test); the stub returned `E_NOTIMPL`. Power BI Desktop shows its error
  dialog as an HTML page in the WinForms web browser control, which stays 2x2 pixels until the
  page script reports its size; the jQuery UI focus search read `textarea.disabled`, the
  exception aborted the script, and the invisible modal dialog locked the main window. The
  dialog now opens at its size and can be closed
- **mshtml**: a document in IE10 or IE11 mode gets an agent style sheet that sets
  `min-width` and `min-height` to 0, the minimum size IE 10 and 11 give flex items. Gecko
  implements the automatic minimum size of the flexbox spec, the item's content size, and a
  page written for IE that sizes a flex item to its container and lets a child scroll had that
  item run out of the container instead. Power BI Desktop's options dialog: the options pane
  grew to 1052 px in a 668 px dialog body and ran over the footer, where the transparent box
  took every click meant for OK and Cancel (a hit-test probe found the click on the pane's
  `SECTION`, not on the button); now the pane scrolls and the buttons work. The sheet changes
  nothing for other elements, whose automatic minimum is zero already, and any rule of the
  page overrides it; the mshtml `style`, `dom` and `events` tests give the same results with
  and without it
- **mshtml**: a `canvas` element has `getContext()`; `getContext("2d")` returns a context with
  the `font` property and `measureText()`, whose `TextMetrics` result carries the text width
  measured with GDI (CSS font shorthand: style, weight, size in `px` or `pt`, family list with
  the generic families mapped to Arial, Times New Roman and Courier New). No drawing method is
  defined, so a script testing for one still finds it missing; other context types return
  `null`. Before, `CANVAS` was a plain `HTMLElement`: the HTML ribbon of Power BI Desktop's
  classic Power Query editor measures its button and tab labels this way, stopped with "Object
  doesn't support this property or method" and left the editor on its loading spinner. The
  mshtml `script` test passes with the three objects (`HTMLCanvasElement`,
  `CanvasRenderingContext2D`, `TextMetrics`) taken off its todo lists and a test of the
  measuring calls added (issue 562)
- **msi**: a commit that changes the size of the string references saves every table again. The
  string pool sets two or three bytes per reference for the whole database, three once it holds
  more than 65535 strings. Only the tables loaded in the session were written; the others kept
  the old size, their rows read back empty, and every call returned success. In a test database
  a table of 9000 rows came back as 6000 bad ones after another table had grown. The missing
  tables are now read before anything is written. dguedry/vstenv describes the defect for the
  setups of Native Instruments (Kontakt 8 8.15.2, Absynth 5); they were not run here (issue 750).
  The setup of Kontakt 8 8.15.2 completes on build 1746, as manub5 reports in
  [giang17/wine issue 62](https://github.com/giang17/wine/issues/62); Absynth 5 was not run
- **msi**: a `DELETE` query deletes the rows it selected. Every deleted row moves the ones after
  it up, and the rows were deleted from the first to the last: without a `WHERE` clause half of
  the table stayed, with one that selects several rows others were deleted in their place (of 1
  to 8, deleting the odd ones left 2 3 5 6 8). They are now deleted from the last to the first.
  Wine 12.0-rc2 empties a table but leaves 5 6 7 8 in the second case. Both `msi` changes come
  with tests that pass on Windows 10, 64- and 32-bit, and the other `msi` tests have no failures
  (issue 750)
- **msi**: the next dialog of an installer stays on the screen when the window manager minimizes
  the one before. msi keeps the centre of the last dialog for the next one and took it from every
  `WM_MOVE`, also from the one a minimized dialog sends with the place of its icon,
  (-32000,-32000), read unsigned. On GNOME the first dialog of the Plugin Alliance Installation
  Manager 1.4.0 setup was set to IconicState right after Wine activated it; the welcome dialog
  then went to (32767,32767), was never mapped, and msiexec waited for a dialog that was not on
  the screen. A minimized dialog no longer moves the centre, and the coordinates are read
  signed. With the first dialog minimized as soon as it is shown, the welcome dialog is at
  (711,338) and mapped in 3 of 3 runs, before (one run) at (32767,32767) and unmapped. Wine
  12.0-rc2 has the same code; what Windows does with a minimized setup dialog was not measured
  (issue 762)
- **winhttp**: a WebSocket ping with data no longer breaks the connection. winhttp answered a
  ping with an empty pong and left the data of the ping in the stream, where the next receive
  took it for a frame header: `WinHttpWebSocketReceive()` failed with
  `ERROR_WINHTTP_INVALID_SERVER_RESPONSE`, an asynchronous session got
  `WINHTTP_CALLBACK_STATUS_REQUEST_ERROR`, and the connection was lost. A server that puts data
  into its keep-alive pings lost every winhttp client at the first one; a ping without data
  went through. The data is now read and sent back with the pong (RFC 6455, 5.5.3), also when
  the pong of an asynchronous session is queued. With a server that sends pings with 3, 0 and
  125 bytes, each followed by a text message, the first receive failed before; now the three
  messages arrive and the pongs carry the same data. The new test passes on Windows 10,
  64- and 32-bit, synchronous and asynchronous. A ping with more than 125 bytes, which RFC 6455
  does not allow, fails the receive; what Windows does with one was not measured. Wine 12.0-rc2
  has the same defect (issue 751)
- **uiribbon**: `IUIFramework::Initialize()`, `LoadUI()`, `GetView()` and `Destroy()` succeed
  instead of returning `E_NOTIMPL`; the application gets `IUIApplication::OnViewChanged()` for
  a ribbon view of height 0, the framework object and the view each have the `IPropertyStore`
  on which applications set the ribbon colours and `UI_PKEY_Viewable`, and
  `UIRibbonImageFromBitmapFactory` (registered, but without an implementation) wraps a bitmap
  in an `IUIImage`. The ribbon markup is not read, no command is created and nothing is drawn:
  an application that relies on the native ribbon for its commands gets an empty one. Power BI
  Desktop's classic Power Query editor ("Transform data") failed with "Could not initialize
  ribbon framework"; it draws its ribbon in HTML and opens with these calls answered
  (issue 562)
- **uninstaller**: `uninstaller --remove <key>` exits with 1 when no uninstall entry matches
  the key; it exited with 0, like a completed removal, after reporting the miss in a message
  box (on stderr with `--silent`). Scripts that remove packages one by one could not tell a
  miss from a removal: removing "Wine Mono Runtime" also removes "Wine Mono Windows Support",
  and the following call for the second GUID returned 0 as well. A matching entry still
  returns 0, also through the 32-bit `uninstaller.exe`, which restarts the 64-bit one
  (issue 576)
- **powershell**: Wine's `powershell.exe` is a stub that returns 0 for every command, and
  installers that ask PowerShell yes/no questions took that as "yes" (the Native Access
  installer looped on "Native Access is running"). The fork runs the subset installers and
  launchers use and returns 1 for anything it did not execute: `Start-Process`/`start` (also
  on the right of `$p =`/`$p +=`, with `-FilePath`, `-ArgumentList`, `-Verb`, `-WindowStyle`,
  `-WorkingDirectory`, `-Wait`, `-PassThru`), `Wait-Process` and `New-Item -ItemType
  Directory`, from `-Command`, `-File` or a bare command line; a script that started a
  process returns the exit code of the first awaited process that failed (Native Access and
  its NTKDaemon setup, Minimal Hub; issues 293, 314). It also answers version queries:
  `$PSVersionTable.PSVersion`, `$Host.Version` and `(Get-Host).Version` with their members,
  quoted strings, numbers and the `-f` operator are written to stdout as PowerShell
  5.1.19041.6456 on Windows 10 22H2 formats them, and a `& { ... }` block runs its body.
  Waves Central 17.1.5 asks `'{0}.{1}' -f $PSVersionTable.PSVersion.Major,
  $PSVersionTable.PSVersion.Minor` at start and stopped at "Waves Central cannot access
  PowerShell"; it now continues to its licence dialog. 14 of 16 query forms give the same
  bytes as the reference VM and 13 also the same exit code: comparisons and `Write-Host`
  return 1 without output, and a script with a statement the subset skipped returns 1 where
  PowerShell reports the last statement (issue 595). It answers the size of a directory tree
  as well: `Get-ChildItem [-Recurse] [-Force] <path> | Measure-Object -Sum Length`, with the
  aliases `ls`, `gci`, `dir`, `measure`, `select` and shortened parameter names, followed by
  `| Select-Object -ExpandProperty Sum` or written as `( ... ).Sum`, writes the sum of the
  file sizes (`Count`: the number of files; hidden entries only with `-Force`). Waves
  Central asks for its cache size with `ls -r "<dir>" | measure -s Length | Select
  -ExpandProperty Sum` and takes anything but a number for 0; the subset returned 1 without
  output. 21 calls give the same stdout bytes and exit code as PowerShell 5.1 on Windows 10
  22H2, 64- and 32-bit (issue 601). And it answers one property of the instances of a WMI
  class or of a registry key: `(Get-CimInstance -Class <class>).<property>` and
  `Get-ItemProperty <key> | Select-Object -ExpandProperty <value>`, each in both spellings,
  with `Get-WmiObject`, `-Namespace`, `-Filter`, `-Query`, `-Name`, `Get-ItemPropertyValue`
  and the aliases `gcim`, `gwmi`, `gp`, `gpv`, for the drives `HKLM:` and `HKCU:` and
  `Registry::<root key>`. Every value is written on a line of its own (array elements, the
  strings of a `REG_MULTI_SZ` and the bytes of a `REG_BINARY` one per line, a
  `REG_EXPAND_SZ` expanded). SoundFlow 6.2.4, which Pro Tools 2026.11 starts, takes the MD5
  of the first line of `(Get-CimInstance -Class Win32_ComputerSystemProduct).UUID` as its
  machine hash; the subset returned 1 without output, SoundFlow logged "App client has
  machine hash: undefined", and its server rejected the login Pro Tools hands over with
  "Missing machineHash argument". It now logs a hash of 32 hex digits. 64 of 69 calls match
  PowerShell 5.1 on Windows 10 22H2 in exit code, in whether stderr is empty and, where the
  value does not belong to the machine, in stdout (64-bit; 63 before the registry had
  `DisplayVersion`, see the wine.inf entry). The five others: a date from
  `Get-CimInstance`, which PowerShell writes in the format of the locale (left out, exit
  code 1), and four calls with a class that does not exist, which `wbemprox` answers with
  an empty result, so no error is written (issue 717). A script with parameters, functions
  or control flow is no longer taken line by line: it is parsed as a whole and carried out
  by an interpreter if every command, parameter, member and type in it is one the
  interpreter has, and left to the subset above otherwise. The interpreter binds the
  arguments behind `-File <script>` to `param()` by position and name, runs functions,
  `if`/`elseif`/`else`, `while`, `foreach`, `switch`, `try`/`catch`/`finally`, `throw`,
  `return` and `exit`, follows `$ErrorActionPreference` and `-ErrorAction`, and has the
  commands installers use on services (`Get-Service` with `.Status`, `.Start()`, `.Stop()`
  and `.WaitForStatus()`, `New-Service`, `Start-Service`, `Stop-Service`,
  `Restart-Service`, `Get-CimInstance Win32_Service`, `Invoke-CimMethod` with `Change`),
  on processes (`Get-Process`, `Stop-Process`, `Wait-Process`, `Start-Process`), on files
  (`Test-Path`, `New-Item`, `Remove-Item`, `Join-Path`, `Split-Path`) and for programs
  (`& <exe>` and by name, with `$LASTEXITCODE`, `2>$null` and `| Out-Null`). The Installer
  Helper of Softube Central 3.1.0 runs `powershell.exe -File service.ps1 stop` before it
  installs; the subset did not pass the argument on, skipped 45 statements of the 88-line
  script and returned 1, the helper showed "The Installer Helper could not be stopped
  (error 1)", and Softube Central was not installed. The setup now completes: `stop`
  returns 0, `pace-running` 1, the helper installs PACE License Support, and `start <exe>`
  registers the `SoftubeInstallerDaemon` service and starts it. 73 of 73 calls (script
  parameters, control flow, error handling, expressions, programs, files, a test service
  that is created, started, stopped, changed and removed, and Softube's script without a
  service) match PowerShell 5.1 on Windows 10 22H2 in exit code, in stdout and in whether
  stderr is empty, 64- and 32-bit; 2 of 73 did before. The 21 and 69 calls of the two
  references above give the same results as before (issue 695, giang17/wine issue 50)
- **taskkill**: `/t` takes a process for the parent only if it was not created after the
  child. A process keeps the ID of a parent that has exited, and Wine hands freed IDs out
  again: Waves Central was started by process 0020, which exited, and 0020 later went to
  `instl.exe`, a child of Waves Central. The two parent IDs formed a cycle, and the
  installer's `taskkill /im COSMOS.exe /t /f` walked it at 100 % CPU without end, so a
  product installation stopped at "Closing COSMOS"; `taskkill /pid X /t` also terminated a
  process whose stale parent ID was X. With a reproduced cycle `taskkill /t` now ends after
  about 63 ms (before: not within 10 s, 4 of 4 runs), and a real parent/child tree is still
  terminated (issue 596)
- **robocopy**: implemented in place of the stub that returned 16 and did nothing. It copies
  a directory (`/S`, `/E` for the tree), removes what the source does not have (`/PURGE`,
  `/MIR`), moves (`/MOV`, `/MOVE`), excludes (`/XO`, `/XN`, `/XC` for an older, a newer and
  a changed file -- same time, other size -- and `/XF`, `/XD` by name with wildcards or by
  full path; an excluded file stays in the source with `/MOV`, `/MOVE`), copies a file that
  differs only in its attributes (`/IT`), accepts `/IS` and `/MT[:n]` (the copy runs in one
  thread), accepts `/COPY:DATSOUX`, `/DCOPY:DATEX` and `/COPYALL` (data, attributes and times
  are copied in any case; with the security flag a file with the same size and time is
  copied again as "Changed", like on Windows; the auditing flag ends with 16 unless the
  process can enable `SeSecurityPrivilege`, which a Wine process always can, so Wine behaves
  like an elevated administrator), retries a failed copy (`/R:n`, `/W:n`), takes
  file patterns after the two directories and the logging switches
  `/NS /NC /NFL /NDL /NP /NJS /NJH`, and returns
  robocopy's exit code mask (1 copied, 2 extra files or directories, 4 mismatch, 8 failed,
  16 fatal). Any other option still ends with 16 and changes nothing. Waves Central 17.1.5
  clears its cache with a batch script that saves two folders with `robocopy ... /e` and
  mirrors an empty folder over `AppData\Local\Waves Audio` with `robocopy ... /mir`; with
  the stub nothing was deleted (6.0 GB after one product installation). The post-install
  scripts of Plugin Alliance plug-ins (Installation Manager 1.4.0, e.g. DS Audio Tantra 2 and
  Thorn) move the presets out of `%TEMP%` with `robocopy ... /E /MOVE /MT ... /is /it`; with
  the three switches rejected as invalid parameters no preset arrived. With "All plugins"
  installed, 53 of 67 calls use `/E /MOVE /MT ... /xo /xc /xn` (Lindell, Unfiltered Audio
  with the Battalion sample library, Louder Than Liftoff, Swivel, fiedler, Knif, Pro Audio
  DSP, Manley, THX, bx_oberhausen) and 3 `/COPYALL` (the NKS files of Battalion); they ended with 16 at
  `/xc` and `/COPYALL` and moved nothing. 104 calls give the same exit code and the same
  tree afterwards (names, sizes, attributes, write times) as robocopy on Windows 10 22H2 run
  as an elevated administrator, with the 64-bit and the 32-bit program; before `/XN`, `/XC`,
  `/COPY`, `/DCOPY` and `/COPYALL` 22 of them ended with 16. Not elevated, Windows ends the
  six calls with `/COPYALL` or `/COPY:...U` with 16. The console output is English and
  follows robocopy's layout without being byte-identical (issues 597, 598, 674, 675)
- **ntdll / kernelbase / wineserver**: the hidden and system attributes of a file stay where
  Windows keeps them. `SetFileTime()` (`FileBasicInformation` with `FileAttributes` 0, which
  means "unchanged") removed them and made a read-only file writable; `CopyFile()` dropped
  them from the copy; together with read-only they were never stored, because the extended
  attribute `user.DOSATTRIB` cannot be written to a file without write permission; and a
  read-only file could not be opened with `FILE_WRITE_ATTRIBUTES` (`ERROR_ACCESS_DENIED`),
  so `SetFileTime()` on it failed. wine-stable 11.0 gives the same results as the fork did;
  upstream solved the last point in Wine 11.22 (`1a796c367ca`), the other three are open there.
  A test program with 33 cases gives the result of Windows 10 22H2 in 32 of them (before:
  14), 64- and 32-bit. Not changed: `CopyFile()` over a hidden file from a source that is
  not hidden succeeds, Windows refuses it with `ERROR_ACCESS_DENIED` (issue 600)
- **ntdll**: MADV_FREE for MEM_RESET (improved page reclaim behaviour)
- **ntdll**: the heap enabled the LFH frontend only for size classes up to 1K; blocks between
  1K and 16K stayed in the backend heap, whose free path writes the free-list links over the
  first 16 user bytes of a freed block (the vtable pointer of a C++ object). Windows 10 19045
  switches every class up to 16K once the frontend is active, after ~2040 allocations or 18
  live blocks, and keeps the content of freed LFH blocks, so use-after-free bugs on such
  objects are silent there and threw `std::__non_rtti_object` under Wine. Measured with
  a probe on both sides, test in `kernel32/tests/heap.c` (`test_lfh_activation`)
- **Unix pipes and sockets on the standard handles (ntdll)**: a FIFO or Unix socket
  inherited on fds 0-2 — the journald stream socket of a desktop launcher, `wine app |
  tee` — reads as `FILE_TYPE_PIPE`, but it is a plain file object and every named-pipe
  call on it failed: `SetNamedPipeHandleState()` with `ERROR_INVALID_HANDLE`,
  `GetNamedPipeHandleState()`/`GetNamedPipeInfo()` with `ERROR_INVALID_FUNCTION`,
  `PeekNamedPipe()` with `ERROR_NOT_SUPPORTED`, `FlushFileBuffers()` with
  `ERROR_INVALID_PARAMETER`. libuv's `uv_pipe_open()` turned the first into `EBADF`, and
  Electron applications started from a `.desktop` file aborted with "Uncaught Exception:
  Error: open EBADF" while creating `process.stderr` (Native Access). ntdll now answers
  these calls for such a descriptor as Windows 10 does for an anonymous pipe: byte mode
  and blocking waits are accepted, message mode is refused with `ERROR_INVALID_PARAMETER`,
  `FilePipeLocalInformation` reports the real buffer size and the bytes pending, the
  closing state once the writer is gone, `PeekNamedPipe()` returns the bytes available
  (copied without consuming them, `tee()` for a FIFO and `MSG_PEEK` for a socket),
  `ERROR_BROKEN_PIPE` on an empty pipe without writer and `ERROR_ACCESS_DENIED` on the
  write end, `FileNameInformation` is an empty name, and a flush succeeds. Only
  `PIPE_NOWAIT` is still refused (`ERROR_NOT_SUPPORTED`; Windows accepts it), because it
  would need `O_NONBLOCK` on a file description the other end shares. Real named pipes
  are untouched, the server still handles them
- **ntdll heap**: the first-fit walk in `find_free_block()` tries 16 blocks of the first
  free list and then continues with the next list, where every block is large enough.
  With many free blocks of nearly the same size the walk took thousands of steps for each
  allocation; blocks of 1 KiB and more are hit hardest, because their LFH bins need
  thousands of live blocks before they are enabled. Dorico 6, ten mode switches: 399 → 9.9
  steps per call, 15.5 % → 0.3 % of the process samples in the walk, 9 % less CPU time,
  2 % more anonymous memory. `kernel32:heap` passes unchanged on both architectures
- **ntdll**: `GetUserPreferredUILanguages()` and its process, thread and system variants
  returned a one-entry dummy list with the current locale and printed a `FIXME` on every
  call. JUCE 8.0.4 asks for the user's display language for every piece of text it shapes
  (twice, for the size and the buffer): with the Cymatics Hotline editor open the message
  came 552 times per second and made up 98 % of the log. Wine 11.17/11.18 implemented the
  family (Alexandre Julliard, `c1197354dfc` to `1350cc58cdc`, cherry-picked with their
  origin): the lists come from `HKCU\Control Panel\Desktop\PreferredUILanguages` and
  `MuiCached\MachinePreferredUILanguages`, fall back to the user's and the system's UI
  language, and resource lookup walks that list with en-US as the last resort. The message
  is gone and the answer is the real list; notepad and winecfg titles under `de_DE` and
  `en_US` unchanged, `kernel32:locale` passes
- **ntdll (debugger attach, wow64)**: attaching winedbg to a 32-bit process — `attach`,
  `bt all` — killed it with a page fault on execute access at an address like
  `0xffbb11b0`. A 64-bit debugger creates its break-in thread at its own
  `DbgUiRemoteBreakin`, and a thread of a wow64 process starts in 32-bit code, so it ran at
  the low half of the 64-bit address (only the old wow64 had a workaround). Backport of
  a9dd4878b14 from Wine 11.22 (Alexandre Julliard, Wine bug 59803): a thread whose entry
  point lies above 4 GB stays in 64-bit code, and the break-in thread is created without
  the thread attach notifications. It replaces the fork's earlier fix, which started the
  thread at the `DbgUiRemoteBreakin` of the 32-bit ntdll; winedbg now shows the break-in
  thread of a 32-bit process at the start of `RtlUserThreadStart`. A 32-bit program in
  `Sleep()` survives `bt all`, an attach/detach and an attach with the 32-bit winedbg,
  vatSys 1.4.20 (86 threads) `bt all` and an attach/detach; without the fix the 32-bit
  program dies in 2 of 2 steps. 64-bit processes and the automatic crash handler, which
  does not attach this way, are unchanged
- **ntdll (file creation time)**: `struct stat` has no birth time on Linux, and Wine reported
  the modification time as `CreationTime` — for a directory that moves whenever an entry is
  created, renamed or removed in it, while a Windows directory keeps its creation time.
  `statx()` with `STATX_BTIME` now supplies the creation time where the file system records
  one (measured on ext4), for `NtQueryInformationFile` (basic, all, network-open and stat
  information), `NtQueryAttributesFile`/`NtQueryFullAttributesFile` and the directory
  listings; without it the modification time stays the fallback. D16 Group plug-ins (Echolite
  1.0.0 and Frontier, JUCE 7.0.8) bind their activation to the creation time of their folder
  under `AppData\Roaming\D16 Group` and write the key into that folder, so every activation
  invalidated itself: "Plug-in requires activation" on the next load (WineHQ bug 51870, cause
  WineHQ bug 36958). They now stay activated across re-insertion and host restarts; a key
  created before this change needs one more activation. A creation time set through
  `SetFileTime`/`NtSetInformationFile` was ignored; Linux cannot set a birth time, so ntdll
  now keeps it in the extended attribute `user.WINECREATIONTIME`, which takes precedence when
  reading and moves with the file on a rename. kernelbase follows Windows for the two calls
  that touch it: `CopyFileW` no longer hands the source's creation time to the copy, and
  `ReplaceFileW` gives the result the creation time of the replaced file. Measured against
  Windows 10 19045 with a probe program (ten cases): Wine now agrees
  in all but one — NTFS name tunneling, where a file recreated under a deleted name within
  seconds keeps the old creation time, is not emulated. `test_file_creation_time` in
  `kernel32/tests/file.c` covers the rest; `ntdll:file` and `kernel32:file` pass on both
  architectures with 0 failures
- **ntdll (attributes of a file)**: listing a directory takes 0.71 ms for the about 800 entries of
  `system32` instead of 1.75 ms, less than unmodified Wine 11.0 (1.27 ms) and 12.0-rc3 (1.17 ms).
  Wine asks for the extended attributes of every file one by one, and the creation time of the
  entry above had added one attribute and a `statx()`, five system calls for a file where
  Wine 11.0 makes three. Now one `statx()` returns the birth time together with the
  other fields, and one `listxattr()` tells which of the three attributes exist, so a file
  without any takes two calls. A dump of attributes, times, reparse tags and file IDs by listing,
  by name and by handle is the same before and after, with links, sockets, hidden files and set
  creation times among the files; `ntdll:file`, `ntdll:directory`, `kernel32:file` and
  `kernel32:volume` pass (issue 827)
- **ntdll (exceptions through Unix frames)**: an exception that has to pass a frame of
  Unix code on the Windows stack — the C++ code of a Winelib program such as yabridge's
  `yabridge-host.exe.so` — ended in a stack overflow of that thread instead of reaching a
  handler. Two defects, both on the way through such a frame: the DWARF decoder did not
  read the operand of `DW_CFA_GNU_args_size`, which GCC emits at calls with stack
  arguments, decoded the rest of the frame's unwind information as nonsense and faulted;
  and the dispatcher called the frame's C++ personality routine from libstdc++ as an
  exception handler, which it is not, and faulted on its answer. Each fault was dispatched
  again on the same thread. Waves Flow Motion in Bitwig through yabridge: inside the
  plug-in's `IPlugView::attached()` the GUI thread ran 608 times through yabridge's frame
  and overflowed its stack, and the editor never opened; in REAPER for Windows under Wine
  the same `attached()` stops with an access violation (WineHQ bug 60350 describes the
  first defect). The decoder now reads the operands of the GNU and `DW_CFA_val_offset`
  opcodes and stops at an unknown one, and a personality routine outside every module is
  no longer called. A Winelib test program whose C++ frame calls a function that raises an
  exception overflowed its stack and now reaches the unhandled exception filter;
  `ntdll:exception` gives the same results before and after
- **ntdll (read-only views under `mlockall()`)**: a read-only view of a section that was
  mapped while `mlockall(MCL_FUTURE)` was in effect did not follow later writes to the
  section. On Linux such a view is a private mapping, and Wine created it readable and
  writable; the kernel fills a locked writable private mapping with copies of its pages,
  which no longer change with the file. The view is now mapped without write access, as on
  the other platforms, and stays a private mapping (from Kuenec, giang17/wine pull request
  36). The shared session memory of win32u is such a view in every process, and upstream
  WineASIO calls `mlockall(MCL_FUTURE)` when the host initialises the driver; the report
  is FL Studio 2026 ending at random after "Failed to get shared session object for window
  class". A test program that maps a read-only view after the call and writes through a
  writable view of the same section read the old content before and reads the new one
  now; `ntdll:virtual`, `ntdll:file`, `kernel32:virtual` and `kernel32:file` have 0
  failures before and after on both architectures
- **ntdll (xmm6–xmm15 across a system call)**: backport of 1d50ae9762c from Wine 12.0-rc2
  (Alexandre Julliard, WineHQ bug 60504). The system call dispatcher saves the floating-point
  state with `xsavec`, and its fast return path reloads MXCSR and xmm6–xmm15 from that frame.
  `xsavec` leaves out a state component the processor holds in its initial configuration:
  with every xmm register zero and MXCSR at its default the SSE area of the frame was not
  written, and the registers came back with what an earlier system call had left there —
  they are callee-saved in the Win64 ABI, so compiled code that kept a zero in one of them
  across a call into the system saw it change. The dispatcher now stores MXCSR and
  xmm6–xmm15 itself when `xsavec` reports the SSE component as not saved. The report is
  from an AMD Ryzen 5 7600X. A reproduction after it (a pattern in xmm6–xmm15, `Sleep(0)`,
  all sixteen registers zeroed, `Sleep(0)`) reads zero registers before and after the
  backport on an Intel Core Ultra 7 265, 3 of 3 runs each, so that processor does not show
  the defect; `ntdll:exception` passes there with 0 failures in 5425 tests after it
- **ntdll (guard page at the stack base)**: backport of 45d4eab6918 from Wine 12.0-rc3
  (Alexandre Julliard, WineHQ bug 60892). `is_inside_thread_stack()` took an address for
  part of the stack when it lay in `(DeallocationStack, StackBase]`, so a guard page that
  begins exactly at the `StackBase` of a thread, memory of another allocation, was handled
  as stack growth: its first access raised no `STATUS_GUARD_PAGE_VIOLATION`, and
  `Tib.StackLimit` changed (a regression of de89ce1bfed, Wine 6.11). The range is now
  `[DeallocationStack, StackBase)`. A thread that puts three guard pages at its `StackBase`
  and accesses each once has counted 0, 1 and 2 exceptions after the three accesses before
  the backport and 1, 2 and 3 after it, as for an allocation elsewhere, and `StackLimit`
  stays (`projects/upstream-120rc3-backports` in the workspace); `ntdll:virtual` and
  `ntdll:exception` have 0 failures after it on both architectures
- **ntdll (`RtlVirtualUnwind2()` with NULL outputs)**: backport of a55cddce983 from Wine 11.8
  (Paul Gofman). On x64 `RtlVirtualUnwind2()` wrote the handler through its output
  pointer without checking it for NULL, and cleared the handler data also for an unwind without
  a handler type. The patch notes of the downstream Cabinet (`Mark12870/cabinet`, section
  `yabridge-teardown-guard.patch`) trace a stack overflow of yabridge's plug-in host to this:
  a plug-in that faults in its own destructor sends the dispatcher down the collided-unwind
  path, which passes a NULL `HandlerData`, and the dispatch recurses until the main thread's
  stack is gone; they name this commit as the upstream fix. That scenario was not run here.
  The new cases in `ntdll:unwind` end the x86_64 test process before its summary with the
  ntdll deployed before the backport (exit 5); after the backport the run passes 455166 tests with 0 failures
- **rstrtmgr**: the Restart Manager works. All its functions were stubs that returned success, so an installer
  was told that nobody uses its files, and an update of a program whose DLL another process had
  loaded ended with "DeleteFile failed; code 5": the updater of FL Cloud Plugins while FL Studio runs.
  `RmGetList()` names the processes that have a file open or loaded, `RmShutdown()` asks them with
  `WM_QUERYENDSESSION`, `WM_ENDSESSION` and `WM_CLOSE` and gives them 30 s, `RmRestart()` starts the ones that called
  `RegisterApplicationRestart()`, which keeps its command line now. Measured against Windows 10: of
  15 cases with a process that uses a file, all but one have the same return values, list entries and
  messages (a console program ends with exit code 0 instead of 0xC000013A), from 32-bit and
  64-bit callers; of a process with eight kinds of windows the same ones are asked and closed. That updater
  (Inno Setup 6.7.1) shows the page with the application, closes it, replaces the DLL and restarts it as
  on Windows. FL Studio itself refuses to be closed that way, because hidden helper windows of it answer
  0; Windows asks hidden windows too. The updater then says so instead of failing on the file. Wine's own
  processes and services are never listed; services and `RmAddFilter()` are not supported (issue 677)
- **ntdll, wineserver**: `NtQueryInformationFile()` answers `FileProcessIdsUsingFileInformation`, the processes
  that have a handle to a file or a view of it (issue 677)
- **virtdisk, mountmgr.sys**: an ISO image can be attached as a drive. `OpenVirtualDisk()` returned
  `ERROR_CALL_NOT_IMPLEMENTED`, `AttachVirtualDisk()` and `GetVirtualDiskPhysicalPath()` were stubs.
  `NTKDaemon.exe` of Native Access mounts the products it downloads as an ISO image with these
  functions and then looks for the volume whose device has the product name "Virtual DVD-ROM" and the
  number from `\\.\CDROM<n>`. The image is attached through UDisks2 as a read-only loop device and
  mounted where removable media go, which the default policy of UDisks2 allows to an active local
  session without a password; mountmgr creates a CD drive for it that reports the vendor, product and
  bus type of Windows 10. An attachment ends with `DetachVirtualDisk()` or when its handle is closed,
  also by the end of the process (gone within 500 ms after a kill), unless it was attached with
  `ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME`. Measured against Windows 10 22H2
  (`projects/virtdisk-iso-735`: the call sequence of the daemon, flags, access masks, error codes, two
  handles on one image): of 133 result lines 127 are the same, 14 were before; a 32-bit caller gives the
  same lines, and five runs in a row leave no mount, loop device or drive letter behind. The six that
  differ: Wine reports 221 instead of 110 as the longest file name of a CDFS volume, fewer volume
  flags and the archive attribute for its files; `ATTACH_VIRTUAL_DISK_FLAG_NO_LOCAL_HOST` creates a
  volume without a drive letter where Windows creates none; and Windows keeps an image from being
  written to or deleted as long as a handle of its virtual disk is open, Wine as long as it is
  attached. On `Monark.iso` of Native Instruments (UDF 1.50) the drive has the label and all three
  files of the image; it is mounted with `unhide`, without which the UDF driver of Linux left out the
  library package, which the image marks as hidden. `AttachVirtualDisk()` takes 63 to 96 ms here. The
  `WM_DEVICECHANGE` broadcast for the new drive is sent from the device thread now: a thread that owns a
  window waited 6.1 s in `AttachVirtualDisk()` for its own window. If the D-Bus system bus cannot be
  reached, `AttachVirtualDisk()` returns `ERROR_CALL_NOT_IMPLEMENTED`; VHD images are not supported. The
  virtdisk tests pass on Windows 10 and in the fork. With it come the backports of `b88f5b1a53d` (the
  bus types after `BusTypeRAID`, Wine 11.2) and `c36a288fb3b` (the name
  `OPEN_VIRTUAL_DISK_VERSION_UNSPECIFIED`, Wine 11.17). On the 12.0 branch the device of a CD volume
  opens its Unix device since Wine 11.18, which the user cannot read for a loop device; the device of
  an attached image opens the image file there, and 126 of the 133 lines are as on Windows
  (`GetFileType()` of the handle of the virtual disk is 1 instead of 0). The setup of that image, run
  from the attached drive with `/s`, ends with exit code 100 after 2.1 s and installs the same 392
  files (64.0 MB) as from the files extracted with 7-Zip; started without the hidden library package it
  had installed nothing after 301 s. The loop device has autoclear set once it is mounted, so it goes
  away with the unmount also when Wine ends while an image is attached and the image is unmounted by
  hand later. An installation through Native Access with daemon 1.33.1, of the product that is
  delivered as `Native_Browser_Preview_Library.iso` (8.5 GB, UDF): the daemon starts the setup on the
  attached image 88 ms after the download has ended, the setup ends with exit code 100 after 103 s
  with 116462 files (8.6 GB) installed, and the image is detached; no mount, loop device or drive
  letter is left (issue 735)
- **ole32**: RevokeDragDrop no longer touches drop targets owned by other processes
  (fixes a crash when closing plugin windows)
- **ole32**: `RevokeDragDrop()` and a drag no longer dereference the public window property
  `OleDropTargetInterface`. Wine released whatever pointer the property held and sent the
  drag notifications to it; anyone can change that property, so a window whose property
  had been overwritten got a `Release()` on a foreign object or a page fault, and the
  registered drop target was never released. Windows 10 22H2 keeps its own record and uses
  the property only as the mark of a registered window: with the property overwritten
  `RevokeDragDrop()` returns S_OK and releases the registered target, with it removed it
  fails with `DRAGDROP_E_NOTREGISTERED`, and a drop target destroyed without a revoke does
  not crash it. ole32 now keeps the pointer in a property of its own
  (`WineDropTargetInterface`) and guards the final `Release()`. A test program of twelve
  cases (property untouched, overwritten, removed, set to NULL, set before registering,
  restored, unmapped address, destroyed target, window destroyed without revoke, and a
  drag with the property untouched, overwritten and removed) gives the results of Windows 10 on both architectures; before, the
  cases with the unmapped address and the destroyed target crashed, the revoke released
  the other object instead of the registered one, and the drag went to the other object.
  One known difference remains: after a drag over a
  window whose property names another object Windows no longer releases the registered
  target on revoke, the fork does. Wine merge request 12752 (open as of 07.12.2026)
  reworks the same functions (issue 692)
- **ole32/combase**: releasing the last stub of an interface no longer hangs a single-threaded
  apartment while a call on that interface is still running in it. `rpc_unregister_interface()`
  waited in `RpcServerUnregisterIf()` for the running calls, which the waiting thread itself has
  to execute; CoDisconnectObject() inside a call followed by the release of another object of the
  same interface was enough. The InstallShield custom action host `ISBEW64.exe` hung this way
  during the upgrade of PACE License Support 5.9.0 to 5.10.4 from the Pro Tools 2026.11 setup.
  Windows 10 22H2 returns from the release at once, completes the running call and fails a
  later call on the disconnected object with `RPC_E_DISCONNECTED`. When the current thread is a
  single-threaded apartment or inside an RPC call, and for CoDisconnectObject(), the registration
  now stays in place and is reused (the RPC runtime keeps a pointer to it). A test program with
  an out-of-process client gives the results of Windows 10 in 64- and 32-bit code; before, Wine
  11.0 and the fork hung in the release, and a later call failed with `RPC_S_UNKNOWN_IF` (issue 703)
- **kernelbase, powrprof, concrt140**: exports that Pro Tools 2026.11 needs. Its copy protection
  resolves a second import table of `AAE.dll` and `opencv_world4100.dll` itself and stops the load
  ("Could not find imported function in specified DLL") where Wine's loader would bind a stub.
  `GetProcessorSystemCycleTime()` handles sizes and groups like Windows 10 22H2 and reports zero
  cycles (it counts DPC and interrupt time, which Wine does not have); `PowerDuplicateScheme()`,
  `PowerDeleteScheme()`, `PowerWriteFriendlyName()` and `PowerWriteDCValueIndex()` are stubs that
  report success like the existing `PowerWriteACValueIndex()`, with the parameter checks and the
  `LocalAlloc()` buffer of Windows, but store no scheme; concrt140 exports the thirteen
  `Concurrency::*EventGuid` data objects with the values of Windows 10; user32 gains
  `SkipPointerFrameMessages()` as a stub like its neighbours (needed by the plug-in Pro Tools
  Sketch; `GetPointerFrameTouchInfo()`, `GetPointerFrameTouchInfoHistory()` and
  `GetPointerPenInfoHistory()`, stubs on the 11.0 branch, are implemented upstream since
  `564cae8afa3`). A static check of the 971 modules under `Program Files\Avid` and
  `Common Files\Avid` (`scripts/pe-import-check.py`) finds no missing export in such a table
  any more; Pro Tools reaches its dashboard and creates a session (issue 704)
- **kernelbase**: `GetFileVersionInfo()` reads the version from the file itself again. Since Wine
  7.17 the file was mapped as an image, and for a native DLL in the system directory that maps
  Wine's builtin of the same name: the caller got the builtin's version, or none where it has no
  version resource. Installers decided on it in both directions. The setup of Avid Cloud Client
  Services 25.12 put `msvcp110`, `msvcr110` and `atl110` of Visual C++ 2012 Update 4 back to
  11.0.50727, and the 12.0.40664 package left a native `msvcr120.dll` at 12.0.21005 while it
  updated the DLLs next to it, because the builtin calls itself 12.0.40664. Update 4 stays in
  place now and all files of the 2013 package are updated. Applications that load the builtin
  did not notice; it matters where an override selects the native DLL (issue 791)
- **kernelbase**: `GetApplicationUserModelId()` and `GetApplicationUserModelIdFromToken()` were not
  exported, so a call through `api-ms-win-appmodel-runtime-l1-1-0` ended the process as an
  unimplemented function. The UA Cloud Helper of Universal Audio's UA Connect 1.11.2 calls it after
  every plugin install; the files were in place, but the helper exited and UA Connect restarted it
  after about 5 s. Both now return `APPMODEL_ERROR_NO_APPLICATION`, as Windows does for a process
  that does not run from a package, with the parameter, handle and token-access errors of Windows
  10 22H2; `GetCurrentApplicationUserModelId()` also rejects a NULL length. `kernelbase_test process`
  matches Windows for x86_64 and i386, apart from a process handle without query access, which Wine
  accepts because the server checks no right on it when it opens the token (todo). The helper still
  exits right after an install, now at the next step of its install notification: the WinRT class
  `Windows.Data.Xml.Dom.XmlDocument` does not exist in Wine, upstream neither (issue 724)
- **kernel32: `CreateThread()` is a function of its own** instead of an import thunk into
  kernelbase. The 64-bit thunk is the hot-patch prefix followed by a rip-relative `jmp`; a hooking
  library that copies the first instructions of a function to a trampoline without relocating
  them copies that jump, and the copy jumps through whatever lies at the same distance from the
  trampoline. According to the source of the change the copy protection of the Soundtoys 5
  plug-ins hooks `CreateThread()` this way and FL Studio crashed loading a project with them.
  That crash is not reproduced: manub5 reports for Soundtoys 5.5.5.19885 in FL Studio 26.2.3
  (giang17/wine issue 55) that Decapitator plays without a crash in 3 of 3 runs with this change
  and in 3 of 3 on a build of `d2d1-dcomp-11.22` without it, where all 23 plug-ins also loaded in
  5 of 5 sessions and the entry of `CreateThread()` was not modified at any sample. An older
  version and a saved project that is opened again are not tested. A probe that copies the
  whole instructions covering the first 12 bytes of the entry and calls the copy faults with `c0000005` before and gets a
  running thread after; 32-bit code is not affected, before or after. The other 783 `-import`
  exports of kernel32 keep their thunks. Taken from Mosen333/wine (Martin Osenkov, branch `d2d1-dcomp-11.23-plugins`, LGPL).
  `kernel32_test thread`: 927 tests without a failure, before and after (issue 769)
- **shell32 (shell items and libraries)**: three things a file browser built on `IShellItem`
  asks for. `CLSID_ShellLibrary` can be created (`REGDB_E_CLASSNOTREG` before); Wine has no
  libraries, so `LoadLibraryFromItem()` and `LoadLibraryFromKnownFolder()` fail with
  `ERROR_FILE_NOT_FOUND` and the other methods are stubs (Windows 10 returns `E_NOTIMPL` for an
  ordinary folder and `E_NOINTERFACE` for a known folder that is no library).
  `IShellItem::BindToHandler()` supports `BHID_EnumItems` (`MK_E_NOOBJECT` before) and returns an
  `IEnumShellItems` over the children of a folder, hidden items included, and an enumerator
  without items for an empty folder, as Windows 10 does for a test folder of four entries and an
  empty one. `IShellItem2::GetBool(PKEY_Volume_IsRoot)` answers (`E_NOTIMPL` before) with the
  values of Windows 10 for a drive root, a folder and a file. According to the source of the
  change the editor of TX16Wx did not open ("Frame not initialized") and its browser showed
  every folder empty; manub5 confirms with TX16Wx 3.8.0d that the browser lists drives, folders
  and files (giang17/wine issue 53). A prefix created before this
  change gets the class with its next prefix update (`wineboot -u`). The three commits are taken
  from Mosen333/wine (Martin Osenkov, branch `d2d1-dcomp-11.23-plugins`, LGPL); the empty folder
  and the hidden items are a correction on top. `shell32_test shlfolder` (2332 tests) and
  `shellole` (260 tests) without a failure; the `BHID_EnumItems` check there left its
  `todo_wine` (issue 769)
- **shell32**: `IShellItem2::GetUInt64(PKEY_Size)` returns the size of a file, also above 4 GB, and
  `ERROR_NOT_FOUND` for a folder, a drive and the computer folder, as on Windows 10; it was a stub, and
  the browser of TX16Wx showed 0 for every file (report by manub5, giang17/wine issue 53, who
  confirms 1 K, 100 K and 5 M for three files). Windows keeps the size from the creation of the item until `Update()`, here the
  current one is read. `shell32_test shlfolder` and `shellole` have no failure
- **msxml3**: a schema in which a type derived by extension declares an attribute of its base type again
  is accepted when both declarations have the same type definition, and the one of the extension counts,
  as with MSXML 6 on Windows 10. Before, `XMLSchemaCache::add()` failed with `E_FAIL`. The schema of
  TX16Wx repeats six attributes this way (report by manub5, giang17/wine issue 53, WineHQ bug 61117); its
  projects needed the next entry as well. Windows rejects an attribute that is declared
  twice in one type or attribute group, or again with another type, and so does this branch. The change is
  in the bundled libxml2, which only msxml3 links. `projects/msxml-dup-attribute-61117/windows-package/dup.js`,
  31 schemas validated against six documents each: 29 as on Windows 10, 16 before; still different are
  `use="prohibited"` in an extension, which Windows applies, and two elements of one name with different
  types, which Windows rejects. `msxml3_test schema`, `domdoc`, `saxreader`, `xmldoc`: 0 failures
- **msxml3**: a saved project of TX16Wx 3.8.0d loads again; before, the plug-in showed
  "CWLib::com_error ... msxml.cpp:158" and came back empty, and saving the project then lost its contents
  (report by manub5, giang17/wine issue 53). A program with a group, a region and a sample comes back with the
  same 17882 bytes of plug-in state, 4602 before. Three things were missing. A schema with an `xs:include` that
  cannot be found was rejected; MSXML 6 ignores the include and fails only if a type is missing (a change in the
  bundled libxml2). A second `add()` for a namespace replaced the first document instead of being combined with
  it, and a document without a target namespace did not get the one it was added for; TX16Wx adds the included
  document first and the schema after it. The SAX reader refused the property `schemas` and the feature
  `schema-validation`. With `validateOnLoad` set to `FALSE` the documents are now compiled on use or by
  `validate()`, which was a stub, and a script can set the property. `projects/msxml-schema-include-53`
  (`include.js`, `files.js`), 86 cases on Windows 10 22H2: error codes aside, the 44 with schemas in memory agree except for 4 in which
  `xs:import` names another namespace of the cache; includes of a schema loaded from a file are still not found. The
  SAX reader does not validate and does not supply default values from the schema. The checks added to `msxml6_test
  schema` and `saxreader` pass on Windows 10 and here, x86_64 and i386, 14 of those in `schema` failed before
- **msxml3**: the WinRT class `Windows.Data.Xml.Dom.XmlDocument` did not exist. The cloud helper of
  UA Connect 1.11.2 builds its install notification from one outside its try block and ended with an
  uncaught `winrt::hresult_class_not_registered` after every plugin install. The class is now a wrapper
  around an MSXML 6.0 document, registered for `msxml6.dll` as on Windows; it keeps white space and
  selects with XPath. `GetXml()`, the errors of `LoadXml()` for an unclosed tag, several root elements
  and an empty document, the empty results of `SelectSingleNode()` and `GetAttribute()` and the
  interfaces of each node type match Windows 10 22H2 (`msxml6_test winrt`, 332 checks, x86_64 and
  i386; `CreateElement()` does not reject an invalid name, todo). `Attributes`, the namespace methods
  of an element, loading from a buffer, saving and the asynchronous loads are stubs.
  The helper now reaches `CreateToastNotification()`, still a stub in wpnapps, catches its `E_NOTIMPL`,
  logs it and keeps running: checked with the install of a UADx demo in `~/.wine`. `wine.inf` registers
  `msxml6.dll` when a prefix is updated; in a prefix not updated since, `wine reg add
  'HKLM\Software\Microsoft\WindowsRuntime\ActivatableClassId\Windows.Data.Xml.Dom.XmlDocument' /v
  DllPath /d 'C:\windows\system32\msxml6.dll' /f`, once with `/reg:64` and once with `/reg:32`
  (issue 724)
- **crypt32**: verifying a signature hashes the signed attributes in the order the signer
  emitted them. The encoder sorts a SET OF into DER order, but a signer may emit the
  attributes unsorted and the signature covers the order it used, so re-encoding produced a
  different hash and verification failed with TRUST_E_CERT_SIGNATURE. Affects any
  application that checks its own Authenticode signature at startup; FL Studio 2026 reported
  that the program could not be verified and exited. Backport of a358d7ecf13 and its test
  840a939ee52 from Wine 11.21 (Michael Nelson, Wine bug 60273): when verifying, the decoded
  attributes are encoded without sorting them. It replaces the fork's earlier fix, which
  hashed the bytes of the message as received. `WinVerifyTrust()` on `FL64.exe` and
  `FLEngine_x64.dll` of FL Studio 26.1.7 returns 0 where Wine 11.0 returns
  TRUST_E_CERT_SIGNATURE, FL Studio starts, and `crypt32_test msg` passes its 1032 tests on
  both architectures (Wine 11.0 fails the new one)
- **crypt32 (certificate-only PKCS12)**: `PFXImportCertStore()` refused a PKCS12 blob that holds
  certificates but no private key, which Windows imports: the Unix side required
  `gnutls_pkcs12_simple_parse()` to return a key. Backport of 0b66fb0932f, its test 30bc071df74
  and 986f9b66de3 from Wine 11.4 (Tatsuyuki Ishi, WineHQ bug 52330): a blob without a key is read
  bag by bag into a store of certificates, and the MAC is checked before the store is parsed.
  The downstream builds of this branch for Cabinet (`Mark12870/wine-d2d1-dcomp`) carried the two
  commits as a patch of their own; its notes give iZotope licences as such blobs, with Product
  Portal failing an activation with "Response Validation Failed" and an authorised plug-in loading
  in trial mode. iZotope was not run here. `crypt32_test store` passes its 587 tests with
  0 failures on both architectures; the crypt32 deployed before the backport fails the import of the cert-only
  blob with ERROR_INVALID_PARAMETER
- **ncrypt**: `NCryptImportKey()` knew only RSA key blobs and failed every import with a
  parameter list with `NTE_NOT_SUPPORTED`. .NET imports an ECDSA public key (`ECDsa.ImportFromPem()`,
  `ImportSubjectPublicKeyInfo()`) as `BCRYPT_ECCPUBLIC_BLOB` with the P-256 magic and one
  `NCRYPTBUFFER_ECC_CURVE_NAME` parameter, so it threw `CryptographicException 0x80090029`.
  SoundFlow 6.2.4, which Pro Tools 2026.11 starts, checks the signature of its feature
  configuration with a P-256 key and could not load the configuration; after the login Pro Tools
  showed "SoundFlow is having trouble starting" under Dashboard > Learn > Tutorials. Backport of
  the ncrypt series from Wine 11.1 to 11.21 (Hans Leidekker, Piotr Caban, Elizabeth Figura):
  0a13e4af4bc, c5ec9b277d7, 4426edc42a5, f16ee9c3ea6, 6f0403ada50, c30414f652c, dc3e79b4258,
  fed526584da, f0d380f2ba0, 4404cd751bc, 62d82e3761d and 20202612034 -- ECDSA P-256/P-384/P-521
  keys, `NCryptDecrypt()`, the OAEP and no-padding flags of `NCryptEncrypt()`, reference-counted
  provider handles, and the builtin no longer prefers a native `ncrypt.dll`. The move of bcrypt to
  SymCrypt (b77b0a29b9e) is not backported, so RSA encryption without padding still fails, now with
  `NTE_INTERNAL_ERROR` from bcrypt instead of `NTE_NOT_SUPPORTED` (its three test checks stay todo).
  Against Windows 10 22H2, `NCryptImportKey()` in six blob forms (64- and 32-bit) and a .NET 10
  reproduction of SoundFlow's import match, except the generic ECDSA magic with a curve name, which
  Windows accepts and Wine rejects, upstream as well; .NET does not use that form. `ncrypt_test`
  passes its 453 tests on both architectures. Pro Tools shows the four tutorials (issue 722)
- **bcrypt**: `BCryptEncrypt()` with `BCRYPT_PAD_NONE` (raw RSA) works with an RSA public key. It
  returned `STATUS_NOT_IMPLEMENTED`; THE OVEN (Plugin Alliance) checks an RSA signature itself
  with it (a 2048-bit `RSAPUBLICBLOB`, a 256-byte block, then SHA-256) and showed "Signature
  integrity check failed with the error code 7" after its activation and on the next start of
  its editor. gnutls has no raw RSA operation; bcrypt exports modulus and exponent and computes
  the power itself (Montgomery multiplication). Lengths and status codes as upstream since Wine
  11.11 (SymCrypt). In the bcrypt test the ten checks of the encryption without padding, todo
  before, pass on both architectures, and the result equals the Windows ciphertext of the test.
  THE OVEN activates and opens without the message. Decryption with `BCRYPT_PAD_NONE` is still
  missing (issue 774)
- **ws2_32**: `SIO_ADDRESS_LIST_SORT` was undefined and every call got WSAEOPNOTSUPP;
  Chromium issues it for every resolution that returns an IPv6 address and discards the
  result on failure (FL Studio 2026's WebView2 hit it 35 times in 18 minutes). Addresses
  are sorted per RFC 6724 §6 with the default policy table. Known difference: with a
  reachable IPv4 network Windows 10 22H2 sorts a global IPv4 address before 127.0.0.1, the
  fork sorts the loopback first (rule 8); the test no longer asserts that order (issue 603)
- **iphlpapi**: `GetAdaptersInfo()` reported one `IP_ADDR_STRING` more than needed for
  every IPv4 address of the host, loopback's included. Windows 10 reports the adapters
  times `sizeof(IP_ADAPTER_INFO)` plus one `IP_ADDR_STRING` only for each address of an
  adapter beyond its first, measured with one and two adapters and with a second address
  on one. Nuendo 15 sizes its second call as a whole number of `IP_ADAPTER_INFO`
  structures, got `ERROR_BUFFER_OVERFLOW`, and crashed on Studio > ADR API network setup.
  The lease times in `IP_ADAPTER_INFO` stay 32-bit in 32-bit code, so the structure keeps
  Windows' 640 bytes there after `time_t` became 64-bit on i386 in Wine 11.19
- **nsi, netapi32**: every NSI request -- the interface, address and route data behind
  iphlpapi -- is a round trip into `nsiproxy.sys`, which runs in a `winedevice.exe` process,
  so even a LUID to index lookup costs about 30 µs where Windows spends a system call. Applications that poll interface data in a loop pay seconds
  for it: JUCE's `MACAddress::findAllAddresses()` issues about 40 requests per call and
  reaches `Netbios()` through a `LoadLibrary`/`FreeLibrary` pair, which reloaded netapi32
  together with iphlpapi, dnsapi, nsi and netutils every time, and the KORG Collection
  engines (JUCE 5.4.7) call it about 570 times per engine load. netapi32 now stays loaded
  once it is loaded, as msvcrt, ddraw and winegstreamer do, and `nsi.dll` answers an
  identical request from a cache for 20 ms: for the NDIS interface and index/LUID tables
  and the IPv4/IPv6 unicast and forward tables; the neighbour, TCP and UDP tables are not
  cached. `WINE_NSI_CACHE_MS` sets the lifetime in milliseconds, 0 switches the cache off.
  One such JUCE call took 5.3 ms, takes 2.0 ms with netapi32 staying loaded and 0.04 ms
  with the cache (99.7 % hits over 5000 calls). KORG LegacyCell shows its window after
  4.6 s instead of 13.1 s (8.8 s with netapi32 staying loaded alone), M1 after 2.5 s
  instead of 7.2 s without the cache. `ipconfig /all` prints the same bytes with and
  without the cache (issue 313)
- **nsiproxy.sys, iphlpapi**: the adapter list only grew. The interface table of
  `nsiproxy.sys` added every interface the host reported and never removed one, so each
  interface that had existed since the `winedevice.exe` of the prefix started stayed an
  adapter: the bridges and veth pairs of containers, VPN interfaces, unplugged USB
  adapters. An interface that came back under its old name got a second entry, and its
  address was reported for the index of the one that was gone. The table now drops the
  entries whose index is gone or has another name, and the lookups by index, LUID and name
  check theirs with `if_indextoname()`. Measured with ten bridges created and removed
  again during one Wine session on a host with 8 interfaces: `GetAdaptersAddresses()`
  listed 18 adapters, now 8; with one bridge created again under its name it listed two
  adapters of that name, the address at the dead one, and `GetUnicastIpAddressTable()`
  reported the old index, now both report the new one. A listing also reads
  `/proc/net/dev` once instead of once per interface, and `GetAdaptersAddresses()` takes
  the adapter GUID from the table it fetched instead of one request per adapter. After the
  ten bridges had come and gone, `GetAdaptersAddresses()` takes 475-483 µs instead of
  1192-1245 µs and `GetIfTable2()` 178-186 µs instead of 372-381 µs (the fork's cache for
  these requests switched off with `WINE_NSI_CACHE_MS=0`). With it comes the backport of
  08dbf01aaa3 from Wine 11.8 (Michał Durak): no NULL dereference when `if_nameindex()`
  fails. WineHQ bug 60465 describes the growing list (issue 689)
- **wbemprox, nsiproxy.sys, propsys**: `root\StandardCimv2` has the class
  `MSFT_NetAdapter`. The namespace connected but held no class, so the query of wyDay's
  TurboActivate for the MAC addresses of the hardware adapters returned nothing; its error 28
  asks to enable the network adapters (reported by vstenv for the Mastering The Mix
  installer, not run here). All adapters but the loopback are listed. Which of them are
  hardware comes from `nsiproxy.sys`, which called every interface but the loopback one: on
  Linux an interface now counts as hardware when it has a device in sysfs
  (`/sys/class/net/<name>/device`), also in `HardwareInterface` and `ConnectorPresent` of
  `GetIfTable2()`. Bridges, veth pairs and tunnels get a `ROOT\NET` device ID, which such
  queries leave out, so that a licence is not bound to a container's interface. On a laptop
  with three network devices and nine Docker interfaces the query returned 0 adapters before
  and the three devices after. In a container whose only interface is a veth no adapter
  counts as hardware. `Win32_UTCTime` exists beside `Win32_LocalTime`, and `propsys` knows
  twelve more names of Bluetooth and association endpoint properties (types as documented by
  Microsoft), among them `System.Devices.Aep.CanPair` and `System.Devices.Present`.
- **sensapi**: `IsNetworkAlive()` returned TRUE and left the last error of an earlier call
  in place. Windows 10 22H2 sets it to 0 on every call with a flags pointer (TRUE with
  `NETWORK_ALIVE_LAN` on a network, FALSE with flags 0 without a network card) and fails a
  NULL pointer with `ERROR_INVALID_PARAMETER`, in 64- and 32-bit code; the function now
  does the same and keeps reporting a LAN. KORG Software Pass 1.3.16 reads
  `GetLastError()` right after the call: with a stale `ERROR_INVALID_HANDLE` there it
  showed "No Internet Connection" and made no request (Wine 11.0, March 2026), so whether
  it went online depended on what an earlier call had left; on this branch it read 0 and
  was online before the change as well. `IsDestinationReachableA/W()` returned TRUE without
  filling the `QOCINFO` or setting the last error; Windows 10 22H2 returns FALSE with
  `ERROR_CALL_NOT_IMPLEMENTED` and leaves the `QOCINFO` alone, with and without a network,
  and so do they now (issues 682, 697)
- **advapi32 / sechost, services**: `QueryServiceConfig2()` failed with
  `ERROR_INVALID_LEVEL` for `SERVICE_CONFIG_FAILURE_ACTIONS`, and the service manager
  dropped the failure actions `ChangeServiceConfig2()` handed it. The custom action of WiX
  `util:ServiceConfig` reads the failure actions of a service that existed before the
  installation (a NULL buffer first, then one of the returned size) and aborts with
  `Failed to get current service config info` on any error other than
  `ERROR_INSUFFICIENT_BUFFER`; dguedry/vstenv describes that stop for the setup of iLok
  License Support 6, which runs through since `rundll32` reports Windows 10 (see there). The
  service manager now keeps the reset
  period, the actions, the reboot message and the command, writes them to the registry
  values `FailureActions`, `RebootMessage` and `FailureCommand` in the format Windows 10
  writes, and reads them at start -- also a `FailureActions` value an installer wrote
  itself, so the PACE license service of an existing prefix reports its three restart
  actions. As measured on Windows 10 22H2 in 64- and 32-bit code: the needed size is the
  caller's `SERVICE_FAILURE_ACTIONS` (40 or 20 bytes for a service without failure
  actions) plus actions and strings, laid out in that order; the A function reports the
  size of the W data; a NULL string keeps the stored string and an empty one deletes it;
  without `lpsaActions` actions and reset period stay, with it and `cActions` 0 both are
  deleted; an unknown action type fails with `ERROR_INVALID_PARAMETER`, a restart action
  on a handle without `SERVICE_START` and a reboot action without the shutdown privilege
  enabled with `ERROR_ACCESS_DENIED`. The test program's 233 compared lines per
  architecture match the Windows result, registry values included; before, every query
  failed and nothing was stored. `sc failure` opens the service with `SERVICE_START` and
  enables the shutdown privilege, as its restart and reboot actions need. A failing
  service still triggers none of the actions (issue 683)
- **advapi32 / sechost, services (configuration levels)**: `QueryServiceConfig2()` failed
  with `ERROR_INVALID_LEVEL` for the failure actions flag, the service SID type, the required
  privileges, the triggers, the preferred node and the launch protection (levels 4, 5, 6, 8,
  9, 12); `ChangeServiceConfig2()` refused 4 and 6, failed for 8, 9 and 12 with
  `RPC_S_INVALID_TAG` and accepted 5 without storing it. The service manager now keeps these
  settings, writes them to the registry as Windows 10 does (`FailureActionsOnNonCrashFailures`,
  `ServiceSidType`, `RequiredPrivileges`, `PreferredNode`, the key `TriggerInfo` with one
  subkey per trigger) and reads them at start, also where an installer wrote them itself: the
  PACE license service of an existing prefix reports its flag and its named pipe trigger with
  two data items. They are stored and reported only -- no trigger starts or stops a service,
  and the service token does not depend on the SID type or the privilege list. Sizes, buffer
  layout (the item data of the triggers lies at the end of the needed size in reverse order),
  accepted values and trigger types, limits and error codes follow Windows 10 22H2 in 64- and
  32-bit code; the test program's 939 compared lines per architecture match, registry values
  and a query after a restart of the service manager included. Not like Windows: a privilege
  list with an unknown name returns success there or `ERROR_INVALID_HANDLE`, changing from
  call to call, and success here (nothing is stored in either case); setting a launch
  protection was not measured and fails with `ERROR_NOT_SUPPORTED`; level 11, undocumented
  and one zero byte on Windows 10, keeps failing with `ERROR_INVALID_LEVEL`. `winsvc.h` gets
  the constants and structures of the levels 8, 9 and 12 (issue 701). A new service reports a
  preshutdown timeout of 10000 ms like Windows 10 since 1709 instead of the 180000 ms of
  earlier Windows versions (issue 702)
- **rundll32, regsvr32**: DLLs that run in these programs see the version of the prefix instead
  of Windows 8. `rundll32.exe` had no manifest and the one of `regsvr32.exe` declared no Windows
  version, so `GetVersionEx()` returned 6.2.9200 in a Windows 10 prefix. WiX runs .NET custom
  actions in `rundll32.exe`: `SetCompatibleOSVersion` in the setup of iLok License Support 6.0.3
  logged `OSVersion=6 >= 10 == False` and the setup ended with 1603 (reported by manub5,
  giang17/wine issue 56). The manifests now declare Windows 8.1 and 10, and nothing else is
  added, as measured in 64- and 32-bit code on Windows 10 22H2: no DPI awareness in either program,
  version 5 of the common controls in `rundll32.exe`. `msiexec.exe` stays as it is, Windows reports 6.0.6000 there.
  The silent setup completes in 3 of 3 new prefixes and registers `PaceLicenseDServices` with its
  failure actions, in 0 of 3 before (issue 821). The silent upgrade from 5.7.1 to 6.0.3 completes
  in 3 of 3 prefixes as well, but waits for a click on a message box that a script of the 5.7.1
  package opens while it is removed; Wine 12.0-rc3 shows it too when 5.7.1 is removed, Windows was
  not measured (tested by manub5 with build 1664). An activation made on that build is not tested
- **sc**: `sc.exe` prints its results on the standard output and has the `config` command.
  An error only went to Wine's debug output before, and scripts search for its text: the
  setup of Avid Cloud Client Services 25.12, which Pro Tools asks for, runs `SC QUERY` for five
  services, waits for "does not exist" and otherwise tries 30 rounds per service. Its MSI took
  173 s and takes 2 to 3 s now, and `sc config <service> start= delayed-auto`, which it calls
  afterwards, takes effect. Lines, exit codes, refused parameters and the state line of a
  running service follow Windows 10 22H2: 73 of 79 calls match, 1 did before. `create` takes
  `start= delayed-auto`, a list in `depend=` and `type= interact`, and refuses unknown
  parameters and values; `queryex` is new. The message itself comes in the language of the
  system, as on Windows, so the Avid script still waits on a system that is not English. Not
  there: `qc`, `qdescription`, `qfailure`, a list of all services, a server name, and `tag=`
  (issue 790)
- **services**: `ChangeServiceConfig()` without a list of dependencies keeps those the service
  has. Every other change, such as that of the start type, removed `DependOnService` and
  `DependOnGroup`; Windows 10 keeps them (issue 790)
- **services**: when the service manager starts, it waits (up to 5 s) until the named pipes
  that the start triggers of the running auto-start services name exist, before the prefix
  counts as started. Windows starts a service with such a trigger when a client opens the
  pipe, so a client only opens the pipe; triggers are not acted on here, the service runs
  as an auto-start service, and the first program of a prefix ran while the services were
  still initialising. PACE License Services (iLok) reports `SERVICE_RUNNING` at once and
  creates its two pipes 0.58 s later; Pro Tools 2026.11, started as the first program,
  opened the pipe 0.13 s too early, once, and showed "Error 2000: An iLok background
  component ... is not running". The wait takes 0.33 to 0.39 s here, and 5 of 5 cold starts
  of Pro Tools reach the dashboard (issue 709)
- **sapi**: the placeholder voice token `Wine Default Voice` carried no attributes, so a
  .NET Framework application enumerating voices got an `InstalledVoice` with `Name == null`
  and `Culture == null`, and every `SpeechSynthesizer.Speak()` failed in the voice matching
  of System.Speech 4.8: `NullReferenceException` in `Helpers.CompareInvariantCulture()`
  (from `InstalledVoice.FirstEnabled()`, when no default voice is resolvable, as with
  Wine's sapi whose category reported no default) or `ArgumentNullException` from
  `String.IndexOf(null)` in `VoiceSynthesis.MatchVoice()` (when one is). The token now
  carries a name, `Language=409`, gender, age and vendor, but deliberately no CLSID: Wine's
  engine is a stub, and a token pointing at it captured the output silently (0 bytes even
  for an SSML prompt that names another voice), whereas without it System.Speech disables
  the token on first use and a real voice wins, or reports "No voice installed on the
  system" when there is none. `ISpObjectTokenCategory::GetDefaultTokenId()` reads
  `DefaultTokenId` under HKCU and HKLM before `DefaultDefaultTokenId`, and
  `ISpDataKey::EnumValues()` is implemented (upstream MR 9733). A native voice remains
  necessary for audio, and the MS Speech SDK 5.1 voices did not speak with this alone:
  their engine (`spttseng.dll`) takes its pronunciations from lexicon classes of
  Microsoft's `sapi.dll` (`SpLexicon` with its user lexicon, `SpCompressedLexicon`) and a
  `SpPhoneConverter`, none of which Wine's sapi has. Creating the engine failed, through
  `ISpVoice` with `REGDB_E_CLASSNOTREG`, while System.Speech went on with the half
  initialised engine and rendered every word as the same 0.52 s of samples. Those classes
  read the SDK's undocumented `.lxa` files and stay native, registered to a renamed copy
  of the SDK's `sapi.dll` (Wine substitutes its builtin for a file named `sapi.dll`); they
  need three object token methods that were stubs or missing, now implemented after
  Microsoft's 5.1 `sapi.dll` (69 probe results identical): `ISpObjectTokenInit::
  InitFromDataKey()`, `ISpObjectToken::MatchesAttributes()` (attribute values compared
  case-insensitively, in token enumeration too) and `GetStorageFileName()` (path kept
  under `<token>\<caller CLSID>\Files`, a new file created empty and reported with
  `S_FALSE`). `ISpVoice` output is then byte-identical to that of Microsoft's complete
  5.1 `sapi.dll`, and vatSys 1.4.20's ATIS pattern (System.Speech into a 48 kHz stream)
  speaks, as do `SelectVoice()` and `<phoneme>` prompts. System.Speech itself needs SAPI
  5.3 interfaces and does not start with the 5.1 `sapi.dll` as a whole. Windows 10 ships no
  default voice in the registry either, but its SAPI picks one when a category without
  `DefaultTokenId` is enumerated or asked for its default (the first token whose `Language`
  contains the user's UI language, else the first token) and stores it under HKCU;
  System.Speech, which enumerates the voices when a `SpeechSynthesizer` is constructed, reads
  only that value and otherwise compares the voices with the thread's UI culture by walking
  `CultureInfo.Parent` up to a neutral culture, which never ends for the invariant culture.
  vatSys sets the invariant UI culture, so saving an ATIS hung forever in
  `SpeechSynthesizer.Speak()`. `GetDefaultTokenId()` and `EnumTokens()` now store the
  default as Windows does, and `SetDefaultTokenId()` is implemented.
  [scripts/speechsdk51-setup.sh](../../scripts/speechsdk51-setup.sh) prepares a 64-bit prefix
  for the SDK voices: it installs the SDK from `SpeechSDK51.exe` in Windows 2000 mode (its
  MSI installs the runtime only there), returns to the previous Windows version, and points
  the four classes at the renamed copy of the SDK's `sapi.dll`; `--check` reports the state.
  In a fresh prefix with .NET 4.8, the vatSys ATIS pattern then speaks without any further
  registration step
- **msvcp**: the stream classes' move constructors and move assignment were exported as
  stubs, so a C++ application calling one aborted with "Call to unimplemented function" —
  Ableton Live's indexer did, on startup in a fresh prefix, so Live restarted it in a loop
  and its browser stayed empty. Implemented for msvcp110, msvcp120, msvcp140 and msvcp_win;
  Live no longer needs a native VC runtime in the prefix
- **msvcp (money facet ids)**: `msvcp100`, `msvcp110`, `msvcp120` and `msvcp140` did not
  export the `std::locale::id` objects of `money_get`, `money_put` and `moneypunct` — twelve
  per DLL, comments in the spec files, upstream as well; `msvcp_win` exported them as stubs.
  Since msvcp100 these ids and `intl` are all the DLL holds of the money facets, the code of
  the classes is in the application. Wine's loader sets an import without implementation to a
  stub, so a module with an ordinary import directory loads anyway (`Kontakt 8.vst3` imports
  eight of the ids from `MSVCP140.dll`). The PACE wrapper of oeksound soothe3 1.0.6 resolves
  the imports of the protected module itself and stopped after the iLok activation with
  "soothe3 could not be loaded … Could not find imported function in specified DLL" — in a
  message box without owner, which lay below REAPER's windows, so that the host looked hung.
  Of the 844 functions in the module's original import table the eight money ids were the
  only ones without an export. The twelve objects are defined and exported now (forwarded
  from `msvcp_win`); soothe3 loads in REAPER 7.82 and draws its editor on the test display,
  Kontakt 8 loads and shows its editor as before (issue 654)
- **msvcp (`set_rdbuf`)**: `basic_ios::set_rdbuf()` was a stub in msvcp100 to msvcp140 and in
  `msvcp_win`, upstream as well. Kontakt 8 calls it when a preset is clicked in its browser, so
  the standalone or the plug-in host ended with "unimplemented function
  msvcp140.dll.?set_rdbuf@?$basic_ios@…"; Kontakt 7 and Komplete Kontrol import it too. It
  stores the new buffer and, unlike `rdbuf()`, leaves the stream state alone. The test passes
  in 32 and 64 bit and with Microsoft's `msvcp140` 14.52; in Kontakt 8.13.1 a click on a preset
  makes four calls and the program keeps running. A native VC runtime is not needed for this
  (issue 734)
- **msvcp (hyperbolic helpers)**: `_FSinh`, `_Sinh`, `_LSinh`, `_FCosh`, `_Cosh` and `_LCosh`, and
  the mangled `_Ctr`/`_Ctraits` members that map to them, were stubs in msvcp60 to msvcp140 and
  in `msvcp_win`. The Kaixo Spektral VST3 demo aborted with "unimplemented function
  msvcp140.dll._FSinh" (giang17/wine issue 37). Backport of the six commits of upstream merge
  request 10942 from Wine 11.10 (`fcb4ce047a2`, `3d1bb905d09`, `03f9037eb21`, `9bd34b1c628`,
  `ac8f33323bb`, `2ab1f5057e4`, WineHQ bug 59453): each returns `y * sinh(x)` or
  `y * cosh(x)`. A test program gets 2·sinh(1) and 2·cosh(1) from all six exports of
  `msvcp140` in 32 and 64 bit; Spektral itself was not run here
- **ucrtbase (complex math)**: `cabs`, `cabsf`, `conj`, `conjf`, `cexpf`, `csqrtf`, `cpow`
  and the MSVC multiplication helpers `_Cmulcc`, `_Cmulcr`, `_FCmulcc` and `_FCmulcr` were
  stubs, upstream as well. Nuendo 15's plug-in set imports all ten, and opening its
  Ambisonics Mixing template aborted with "unimplemented function ucrtbase.dll.cabsf" as
  soon as the VST MultiPanner loaded. The C99 functions are ported from musl like the
  existing `cexp` and `carg`; their edge cases (errno, `_matherr`, Inf and NaN) were
  measured on Windows 10 in both architectures, and `cpow` takes `pow()` for a real base
  and exponent as Windows does (`cpow(2, 3)` is exactly 8)
- **msvcrt/ucrtbase (`_hypot`, `_hypotf`)**: both returned the musl result without a math
  error, so an overflow reached neither `errno` nor the application's `_matherr` handler,
  and `cabs`/`cabsf` inherited that. Measured on Windows 10 through ucrtbase and
  msvcrt.dll in both architectures: `_hypot` reports `_OVERFLOW` with `ERANGE` everywhere,
  handing `_matherr` the magnitudes scaled by 2^-600 on x86_64 and by the larger one on
  i386, where every subnormal result — an exact one such as `_hypot(1e-320, 0)` included —
  is reported as `_UNDERFLOW` without touching `errno`; `_hypotf` reports `_OVERFLOW` on
  x86_64 only, with the arguments as passed. Inf and NaN arguments are not reported
- **advapi32 (credential attributes)**: `CredWriteW` dropped `CREDENTIAL.Attributes`, and
  `CredReadW`/`CredEnumerateW` returned none. Steinberg's License Engine marks its stored
  refresh token with an attribute (`isUtf-8`) and discards a token without it ("1.1 Format
  refresh token detecting -- resetting"), so closing the Activation Manager signed the user
  out and every Steinberg product opened its login page at start. The attributes are now
  stored with the credential and returned by the read, enumerate and ANSI functions; a
  conformance test in `dlls/advapi32/tests/cred.c` covers the round trip
- **dbghelp (minidumps)**: with `MiniDumpScanMemory`, `MiniDumpWriteDump()` scans the thread
  stacks it writes for pointers into the loaded modules and sets `ModuleReferencedByMemory` on
  those modules before the `ModuleCallback`, as MSDN describes. The common crash-handler callback
  keeps only the modules with that flag; Wine never set it, so the minidumps Steinberg's crash
  handler writes (Cubase 13/15, HALion Sonic and The Grand 3 standalones; dump type
  `MiniDumpScanMemory | MiniDumpWithIndirectlyReferencedMemory`) carried an empty module list, and
  no crash address outside the EXE could be attributed. A dump of the own process is written on
  the calling thread, with that thread in the thread list and only the other threads suspended
  (backport of bcff0d4155f from Wine 11.21, Wine bug 60547), so the callbacks run on the thread
  that called `MiniDumpWriteDump()`, as the upstream test expects of Windows. A crash handler that
  suspended the other threads before the dump no longer hangs on the loader lock inside dbghelp:
  ntdll's Wine entry points for the system-info stream are resolved when the DLL attaches, and the
  version information of the own process's modules is read from the mapped images instead of
  through `GetFileVersionInfoW()`, which loads each file through the loader. The debug entry
  points that every builtin module resolves in ntdll on its first debug check (`winecrt0`) are
  found through the PEB module list and ntdll's export table instead of through
  `GetModuleHandleW()`/`GetProcAddress()`, which both take the loader lock, so the first debug
  check of a module no longer waits for a suspended thread either: a crash-handler probe that
  holds the loader lock in another thread writes its dump without having used dbghelp before,
  64- and 32-bit. This part is in a static library and reaches a module when it is rebuilt.
  Conformance tests in `dlls/dbghelp/tests/minidump.c`
- **avrt (MMCSS)**: `AvSetMmThreadCharacteristics`, `AvSetMmThreadPriority` and
  `AvRevertMmThreadCharacteristics` were stubs. A thread that registers for the `Pro Audio`,
  `Audio`, `Capture` or `Playback` task is now scheduled `SCHED_FIFO` (priority 3 at
  `AVRT_PRIORITY_NORMAL`, 5 at `AVRT_PRIORITY_CRITICAL`, the level of a JACK client thread),
  and the revert puts it back to `SCHED_OTHER`. Ableton Live 12 registers its audio workers
  this way (26 on a 20-core machine) and waits in every audio cycle for the slowest of them;
  as ordinary threads they lost the race against the GUI often enough that Live's CPU meter
  showed 140–4900 % on an empty set and jackdbus logged hundreds of xruns per minute, with
  the fix 6–8 % and none after the engine start. Needs a non-zero `RLIMIT_RTPRIO` in the
  Wine process (the `audio` group's `rtprio` limit); otherwise, and with
  `WINE_AVRT_RTPRIO=0`, the threads keep their previous priority. `WINE_AVRT_RTPRIO=<n>`
  sets the CRITICAL level. Other MMCSS tasks (`Games`, `Window Manager`, …) are left alone:
  Windows caps MMCSS threads through `SystemResponsiveness`, Linux has no such limit.
  `mmdevapi` registers its own pump thread (`audio_client_timer`, the last stage before the
  device) the same way, so a WASAPI client's mix is not handed to the hardware by a thread
  that ranks below the client's audio threads; Cubase 15 through its built-in ASIO driver had
  six `Audio Realtime` threads at SCHED_FIFO 4 and the pump at nice -19 before.
- **winealsa (mmdevapi)**: `IAudioClient::Start()` on a render stream whose ALSA device ran
  dry after `Stop()` recovers the device before writing to it. In that state
  `snd_pcm_avail_update()` returns `-EPIPE`, and `alsa_start()` passed the value on as an
  unsigned frame count; after alsa-lib's `snd_pcm_recover: underrun occurred` the retried write
  read past the end of the stream buffer, and `mmdevapi` stopped at its assertion
  (`unix call 6 returned status c0000005`). The window lies between the device running dry and
  the next period of the stream's timer, which recovers it. Studio Pro 8 hit it when closing
  its main window and when loading a project. A client that stops and restarts a 30 ms
  shared-mode stream at random phases aborted within the first 100 of 1000 rounds in three of
  three runs before, and ran all rounds after. Upstream has the same code (wine-11.20 and
  master of 2026-10-19)
- **winealsa (MIDI input)**: system exclusive input that arrives while the application has no
  buffer queued is kept and handed to the next buffer it adds, instead of being dropped. An
  application typically queues a few buffers and adds each one again from its `MIM_LONGDATA`
  callback; when that callback is slow, a dump at full MIDI speed finds the queue empty for a
  moment. FM-Alive DX Manager (255-byte buffers) got 3590 and 3846 bytes of 4104-byte Yamaha DX11
  voice banks that arrived complete at the ALSA port, and its Patch Viewer never finished
  syncing; now all five banks list their 32 voices. A test client with three 255-byte buffers
  whose callback pauses 400 ms at the start of each message, fed 4104-byte dumps in 256-byte
  events every 82 ms through `Midi Through`, received 3589 bytes of each before and all of them
  after, 64- and 32-bit (`projects/midi-sysex-647` in the workspace). The pending bytes are
  delivered from the record thread, at most 256 KiB per port, and dropped on `midiInStop()`,
  `midiInReset()` and close; nothing is kept for an application that never queued a buffer.
  Upstream has the same code (master of 2026-11-20, wine-11.22-138)
- **mmdevapi, winmm, winepulse (audio formats)**: in shared mode `IAudioClient::IsFormatSupported()`
  compares channel count and sample rate with the mix format and returns `S_FALSE` with the
  closest format when they differ. With the Pulse driver it returned `S_OK` for any number of
  channels. TONEX Modeler (IK Multimedia TONEX CS 2.4.2) asks for 64 channels on a stereo input,
  and after the `S_OK` its `Initialize()` failed: "Couldn't open the input device!" (reported by
  manub5, giang17/wine issue 57; on a build of the 11.22 branch, which has the check, the Modeler
  opens the input). `Initialize()` now returns `AUDCLNT_E_UNSUPPORTED_FORMAT` as well for another
  rate or channel count, unless the program sets `AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM`, or
  `AUDCLNT_STREAMFLAGS_RATEADJUST` for another rate. winmm sets the first flag and leaves the
  conversion of rate and channels to the audio client. The Pulse driver accepts 24-bit PCM.
  Backports of f8470906c25, af737dab8d9, 8b1e971fb9e, 3eda8f91607, bb465ced5a3, c3a1bc86134,
  9c554d2df99, e237972495d, a55f488c75b and 5a992a78cf4 (Giovanni Mascellani) and 12154421e34
  (Bernhard Übelacker) from Wine 11.3 to 11.6, without their changes to the tests. Measured with
  virtual stereo devices at 48000 Hz on the Pulse and the ALSA driver: 24 PCM formats from 8000 to
  96000 Hz open with `waveOutOpen()` and `waveInOpen()` as before; the winmm `wave` and the dsound
  `dsound` and `dsound8` tests have no failures before and after; the mmdevapi `capture` test of
  12154421e34 ended early before and has no failures now. REAPER plays through WASAPI in shared
  mode, WaveOut and DirectSound. TONEX itself was not run here (issue 823)
- **msvcrt (ucrtbase)**: the tmpnam() family returns names in the temporary directory as
  the UCRT does (`<temp>\u<pid>.<n>`, one prefix letter per function, base 36), instead
  of the `\s<pid>.<n>` form in the drive root that only the classic msvcrt.dll uses.
  Measured on Windows 10. libzmq builds its signaller socket pair from `_wtmpnam_s()` and
  `_wmkdir()`; with the root form a process whose current drive is `Z:` cannot create
  the directory and Native Instruments Kontakt 7 aborted at start-up when launched from
  a Unix working directory. Upstream since wine-11.19 (`d8e85ca62a5`, MR 12102)
- **AF_UNIX sockets (ws2_32, wineserver, ntdll)**: Unix-domain socket support, based on
  the long-standing wine-staging patch set plus hardening and five conformance fixes of
  our own — a socket is given its family before bind, a bound socket is reported as a
  reparse point by GetFileAttributes and can be opened and queried through CreateFile with
  FSCTL_GET_REPARSE_POINT, and an address carrying only the family (namelen 2) is accepted
  and leaves the socket unnamed, as measured on Windows. With these the ws2_32 AF_UNIX
  conformance tests run at all (upstream they skip) and pass. A connect to a path without a
  socket file fails with WSAECONNREFUSED and one below a missing directory with WSAENETDOWN,
  blocking and nonblocking, as measured on Windows 10 22H2 (before: WSAEINVAL and error 2;
  FL Cloud Plugins probes its install helper this way and logged error 10022). Needed by applications that talk to a local helper over a Unix socket;
  FL Studio's Cloud plugins install normally instead of spinning on a socket that never
  appears
- **wineserver (opening files)**: the server no longer loses memory with every file it opens.
  The AF_UNIX patch resolves the Unix name of a file for sockets as well and had left the
  older call in place, so `realpath()` ran twice for each regular file or directory and the first
  result was never freed. In 20 runs of a program that creates and deletes 4 KB files for a
  quarter of a second each the data segment of the wineserver grew by 13.6 MB, now by 0.3 MB as in
  Wine 11.0; creating, writing, reading and deleting such a file takes 67.9 µs instead of 72.5 µs
  (Wine 11.0: 68.2 µs) (issue 827)
- **ws2_32 (length of a Unix socket address)**: `bind()` no longer overwrites the stack of the caller when
  the length of an AF_UNIX address is above the 110 bytes of `sockaddr_un`. A program that passed
  `sizeof(struct sockaddr_storage)`, 128 bytes, could crash after a successful `bind()`, one that passed 200
  bytes crashed in it. The code came with the AF_UNIX patch. Windows 10 ignores what is behind
  `sockaddr_un`, ends the path at its null or with the given length, and accepts a path that fills all 108
  bytes without a null. `connect()` paid no attention to the length, and such a path failed with `WSAEINVAL`.
  In 44 cases with lengths from 1 to 60000 bytes `bind()`, `getsockname()` and `connect()` now return
  what they return on Windows 10, in 64-bit and 32-bit processes; `ConnectEx()` follows the same rule and was
  not measured there. `test_afunix_length()` in `ws2_32/tests/sock.c` passes on Windows 10 and on both
  architectures here (issue 828)
- **WebSocket Protocol Component (websocket)**: `websocket.dll` implements the client and
  server side of the WebSocket Protocol Component API, whose exports upstream are stubs:
  handle creation and property validation, the client and server handshakes (random
  `Sec-WebSocket-Key`, SHA-1/base64 `Sec-WebSocket-Accept`, subprotocol and extension
  selection), the `WebSocketGetAction()`/`WebSocketCompleteAction()` send and receive action
  queues, masking (with the zero-key form used when masking is disabled), fragmentation by
  send and receive buffer size, streaming UTF-8 validation, ping/pong with an automatic pong
  on a received ping, and the close handshake. Buffers follow the layout the .NET Framework
  `WebSocketProtocolComponent` expects — a receive area at the start of the allocated buffer,
  a send area after it, received payloads unmasked in place — so
  `System.Net.WebSockets.ClientWebSocket` works. The conformance test in
  `dlls/websocket/tests` was first run with the native `websocket.dll`; the builtin
  reproduces that trace line by line (200 checks, no structural difference once addresses,
  keys and masks are normalised). Not mirrored: a fragmented message whose first frame
  carries a reserved bit without a negotiated extension, which native delivers as a custom
  message and the builtin rejects as a protocol error. NinjaTrader 8 logged on and then
  stopped with "The type initializer for 'System.Net.WebSockets.WebSocketProtocolComponent'
  threw an exception" at `fixme:websocket:WebSocketCreateClientHandle … stub`; its
  simulation data connection now comes up
- **GDI+ font metrics and text baseline (gdiplus)**: three things, measured against Windows
  10 with Terminus (TTF) Bold 4.39, the font vatSys ships. `GdipCreateFontFamilyFromName()`
  finds a family whose only face is bold (backport of e6e9d7627c0 from Wine 11.17): the
  lookup compared the face's full name "Terminus (TTF) Bold" with the family name and
  failed, and .NET fell back to GenericSansSerif, Tahoma here. A font that sets
  `USE_TYPO_METRICS` (OS/2 `fsSelection` bit 7) reports its typographic metrics as cell
  ascent, descent and line spacing — 833/167/1090 for Terminus, as Windows reports them,
  where hhea says 849/183/1122. `GdipDrawString()` places the baseline where Windows GDI+
  does: at the cell ascent scaled to the em size and rounded, or at GDI's hinted ascent
  (`tmAscent`) when the font has a VDMX table and that is larger — not at `tmAscent`
  unconditionally (94 of 94 family and size pairs on Windows 10, 69 of 70 under Wine
  afterwards; before, the digits of 16 px Terminus sat one row lower than on Windows). With
  the three and the 45 px slider, the digits under vatSys's brightness sliders are complete,
  as on Windows
- **GDI+ text metrics from the outline (gdiplus, win32u)**: gdiplus selects its fonts with
  `ANTIALIASED_QUALITY`, and a font selected with that quality keeps the outline's advances
  for `GGO_METRICS` and the measurements built on it where the strike metrics above would
  take the embedded bitmap strike. GDI+ on Windows measures the outline's advances
  regardless of a strike (Windows 10: 9.0 px per character for Terminus (TTF) Bold at 18 px
  and 7.0 at 14 px, where the strikes are 10 and 8 px wide; the reporter's Windows: 180.00
  for 20 characters at 18 px) and rasterises the outline, as Wine's gdiplus does through
  `GGO_GRAY8_BITMAP`; with the strike's advance in the measurement and the outline in the
  rasterisation, vatSys's connection window wrapped its "Disconnect" button — a 100 × 30 px
  `Graphics.DrawString()` with a default `StringFormat` in the application's own button
  class — after nine characters, "Disconnec" / "t", once connected. For GDI itself the
  reporter's Windows reports the outline for ANTIALIASED quality (9 px and ABC 0/8/1 at
  18 px against 10 px for DEFAULT and CLEARTYPE), which Wine gives now; DEFAULT quality,
  the `TextRenderer` measurement of the strip fields, keeps the strike
- **ntdll (wake-up of a terminated waiter)**: a wake-up is no longer lost when the thread it
  goes to has been ended with `TerminateThread()`. `RtlWakeAddressSingle()` wakes the first
  thread waiting on an address, and the release of a critical section — the loader lock, for
  example — passes the lock on with that wake-up. The queue entry of a terminated thread stayed
  linked, so the wake-up could go to the dead thread, and the free lock had no owner until the
  5 second timeout of another waiter ran out (`err:sync:RtlpWaitForCriticalSection` with
  `blocked by 0000`). A terminated thread now takes its entry out of the queue or, when the
  wake-up has already been spent on it, hands it on to the next waiter on the same address;
  32-bit threads are covered as well. Seen when Fender Studio Pro 8 quits: `dspshell.dll`
  terminates its worker thread after a 5 second timeout of its own while the worker waits for
  the loader lock, and nine more threads then waited another 5 seconds. The process is gone
  8.6 s after Ctrl+Q instead of 14.1 s. In a test program that terminates the first of two
  threads waiting for a critical section, the second one got the section after 4950 ms
  (64-bit) and 4945 ms (32-bit), on unmodified Wine 11.0 as well, and gets it after at most
  1 ms now (issue 287)
- **shell32 (`IFileOperation::DeleteItem()`)**: `IFileOperation::DeleteItem()` and
  `DeleteItems()` are implemented; Wine had stubs that return `E_NOTIMPL`. A deletion goes
  through `SHFileOperationW()` with the flags of the operation, so `FOF_ALLOWUNDO` moves the
  file to the trash, and the progress sinks get `PreDeleteItem()` and `PostDeleteItem()`.
  `DeleteItems()` takes an `IShellItemArray`. The Steinberg Library Manager removes replaced
  and obsolete VST Sound containers this way and ignores the error: it logged the deletion as
  done, copied the old container over the link to the new one, and the content update never
  completed. With the change, all 27 files of a MediaBay content update went to the trash, and
  the Library Manager reports nothing left to install or update (issue 346)
- **msi (cost of a feature's children)**: `MsiGetFeatureCost()` with `MSICOSTTREE_CHILDREN`
  read the list of child features as features and followed arbitrary memory. The setup of
  Cubase 13 asks for two features this way and crashed before its first dialog (issue 324)
- **comdlg32 (folder picker)**: the dialog stays open when the folder that was typed does not
  exist. It reported "file does not exist" and returned the folder nevertheless; the Cubase hub
  then called it write-protected (issue 328)
- **pwrshsip, wintrust, msisip (signed PowerShell scripts)**: `WinVerifyTrust()` checks the
  Authenticode signature of `.ps1`, `.psm1` and `.psd1` files. Wine had no subject interface
  package for them, and Steinberg's `Setup.exe` stopped with "preinstall.ps1: not trusted". The
  new `pwrshsip.dll` finds the signature and verifies the hash; it does not create or remove
  signatures. For MSI packages the hash is still not checked, now with a `FIXME` that says so
  (issue 317)
- **secur32 (`DecryptMessage()`)**: for an incomplete message the function returns the right
  number of missing bytes (backport from Wine 11.6, Nikolay Sivov). Minimal Hub received only a
  part of the answer to its `oauth/token` request and waited for the rest forever
- **shell32, winemenubuilder (long path of a shortcut)**: `IShellLink::GetPath()` returns the
  long path unless `SLGP_SHORTPATH` or `SLGP_RAWPATH` asks for another form, and shortcuts are
  started with it. MSI writes the 8.3 name into a shortcut whose target is `[!file]`, and an
  application started that way saw the short name as its own path: the standalone versions of
  The Grand 3, HALion Sonic and Groove Agent SE stopped with "Skin file not found" (issue 320)
- **msvcrt (C++ exceptions on older threads)**: a thread that existed before
  `vcruntime140_1.dll` was loaded finds the handler of its first C++ exception. Its state read
  as 0 instead of -2, the search missed the catch block, and the process ended in
  `terminate()`. FL Studio loads the DLL from a worker thread, and the KORG ARP 2600 plug-in,
  which throws and catches an exception on the main thread, took it down. Upstream has the same
  change since Wine 11.20 (`86b80d02b66`)
- **vcruntime140 (`__C_specific_handler_noexcept()`)**: the handler of `noexcept` functions
  with `__try` blocks is implemented. With the stub, the first exception in such a function
  recursed until the stack was full, and the Steinberg Library Manager hung when the MediaBay
  installer started it (issue 316)
- **msacm32**: a process that exits no longer spins on an audio codec that cannot be closed,
  seen when FL Studio quits. Opening and closing a driver from several threads left freed
  entries in its list, and the exit retried the same entry forever; the lists are protected by
  a lock now, and the exit gives up on such an entry (issue 374). `acmDriverAdd()` with a
  driver name returns the driver it has added instead of an error
- **start**: a long URL no longer overwrites the stack. `start.exe` copied everything behind
  the last separator into a buffer of `MAX_PATH` characters without a check, so `start
  studiopro://…` with a login code of 430 characters crashed and the login never reached the
  application (issue 306)
- **winmm, winealsa, mmdevapi (MIDI devices after start-up)**: a MIDI device that is plugged in
  or switched on while an application runs is found without a restart. The devices are counted
  again on every query, a port that comes back gets its old number, and trailing devices that
  are gone are left out of the count. Applications are notified the way Windows does it, with
  device interface events that Ableton Live 12 waits for and a general device change message
  that JUCE uses (giang17/wine issue 7, issue 378)
- **mmdevapi, winealsa (audio devices with many channels)**: a device with more than 32
  channels no longer overruns a channel map of 32 entries; PipeWire's ALSA plug-in offers such
  devices. `GetSharedModeEnginePeriod()` returns `E_POINTER` for a NULL argument, which the
  built-in ASIO driver of Steinberg passes when a device cannot be opened
- **ws2_32 (network list)**: `WSALookupServiceBegin()`, `WSALookupServiceNext()` and
  `WSALookupServiceEnd()` list the connected networks (namespace `NS_NLA`). They were stubs;
  Chromium asks for the list at start, logged an error per process and treated the connection
  as unknown. Other namespaces still fail, now with `WSASERVICE_NOT_FOUND` (issue 282)
- **wmic, wbemprox (file versions)**: `wmic datafile where name="…" get Version /value` works:
  the `datafile` alias, the `WHERE` clause and `/value` (backport) were missing, and the output
  is ANSI text also when it goes into a pipe. The query looks only at the drive and the
  directory it names; it used to walk every drive, with `Z:` the whole file system of the host.
  Native Access reads the version of its daemon this way (issue 368)
- **ntdll (queue of `RtlWaitOnAddress()`)**: the lock of a wait queue spins for a moment before
  it yields, and there are 1024 queues with a better distribution instead of 256, so threads
  that wait for different addresses share a lock less often (three commits by Marc-Aurel Zent,
  upstream merge request 10829)
- **advapi32 (`CloseThreadWaitChainSession()`)**: the function is exported as a stub like its
  neighbours. The Grand 3 calls it on exit, and the missing export ended every run in a crash
  dialog (issue 321)
