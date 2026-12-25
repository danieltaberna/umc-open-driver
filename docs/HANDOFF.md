# Handoff: UMC22 Open Driver (state at 2026-12-07)

This document is for whoever picks up the project next (a new Claude session or a developer). For
what the product is and how to use it, read [README.md](../README.md). For device facts, read
[hardware.md](hardware.md); for the service's control protocol, read [protocol.md](protocol.md).

## 1. What this is, in one paragraph

This is a replacement for Behringer's 2009 `BEHRINGER_2902_X64_2.8.40` driver for the **Behringer UMC22**
(TI PCM2902, USB `08BB:2902`, USB Audio Class 1.0, full speed). The UMC22 is bound to Microsoft's
**WinUSB**, so there is no kernel code of our own. A per-user background process, **umc22svc**, owns the
device and runs the isochronous USB engine, the DSP and the mixer. A thin ASIO DLL connects DAWs to it
through shared memory. It also has multi-client support, loopback inputs, a WASAPI bridge that plays
Windows audio through the UMC22 next to ASIO (replacing Voicemeeter), and a WinUI 3 control panel.

**Decisions the user made, which should stand:**
- WinUSB + user-mode ASIO, no kernel driver;
- features modelled on SSL 360, Focusrite Control 2 and Audient;
- a **low CPU and RAM** budget, which is a hard requirement;
- a WinUI 3 panel;
- reverse engineering of the Behringer binaries is allowed if ever needed (it wasn't).

## 2. Current state: everything below works on the real device

| Area | Status |
|---|---|
| USB engine (`src/usb`) | Full duplex at 32 / 44.1 / 48 kHz. 0 errors in 5-minute runs. About 1% CPU. |
| Service (`src/service`) | Multi-client (up to 8). Idle stop after 2 s, then 0 CPU. Hot-plug. Recovers from USB bus errors without a DAW reset. Writes an event log. |
| ASIO DLL | 64-bit `umc22_asio.dll` and 32-bit `umc22_asio32.dll`, **both registered** as "UMC22". Buffers 32–2048 samples. Loopback is bit-exact. |
| DSP (`src/dsp`) | Trim/phase, HPF, gate, compressor, 3-band EQ, mono modes, client faders, monitor mix, swap/mono, limiter, TPDF / noise-shaped dither. Stages that are off cost nothing. |
| Windows bridge (`src/service/WinBridge.*`) | Loopback-captures a virtual output device (VB-CABLE, Voicemeeter VAIO, …) into the mix, and optionally renders the inputs into a cable for Windows apps. A `DriftResampler` per direction locks the clocks (tested at ±300 ppm, 48k↔44.1k). Verified live on "Voicemeeter AUX Input": 0 dropouts. |
| Panel (`src/panel`) | "Modern analog" look (faceplates, knurled knobs, needle VU meters, LCD strip). Home (the "overview") is one 19" rack (`Theme.Rack` / `Theme.RackUnit`, scaled by a DownOnly Viewbox at a 1040 px design width): the device drawing (silver rim kept) as the top unit with working RESTART / SETTINGS push buttons, working knobs and switches (GAIN 1/2 = digital trim `in1/in2.trim`, OUTPUT = `out.volume`, DIRECT MONITOR = `mon.on` with a small `mon.level` knob shown under it while on, new MUTE / DIM = `out.mute` / `out.dim`; `DeviceView.HwKnob` / `HwSwitch`, bound with `ParamBinder.Bind`) and a STATUS light (green running, amber ready, red offline; click = Troubleshooting), a Mic FX unit (the channel strip as small knobs for input 1 or 2: low cut, noise gate, compressor, EQ, plus "To apps" with the Windows-mic state in plain words: which device to pick in apps, or that a 2nd cable is needed), a levels / output VU / computer sound unit, and an LCD status unit whose buffer readout is a dropdown. MONO buttons under each CLIP ladder drive `input.mode` (both = mono-sum). The buffer size is a stepper on the LCD strip (`buffer <n>`, live: running hosts get an ASIO reset request). The window opens at 1100×720 logical pixels. One seamless backdrop under the title bar, nav and pages (no Mica; NavigationView pane/content brushes are transparent in App.xaml). **Home** + **Settings** with plain names for non-technical users (Mixer / Mic & instrument / Speakers & headphones / Computer sound / General / Troubleshooting; same indices as before). Routing is in words: Mixer → "What you hear" (A bus) and Computer sound → "What the other apps hear" (B bus). Scenes were removed from the UI at the user's request. Force restart on Home, in Diagnostics and in the tray. The self-test passes. |
| Tests | `umc22_tests.exe`: 28/28 (descriptors from a real-device fixture, scheduler, conversion, DSP, drift resampler). |
| Icon | `assets/umc22.svg` master → `assets/umc22.ico` (via `installer/make-icon.ps1`). Embedded in the panel and the service. |

**Measured at 64 samples / 48 kHz over 5 minutes:**
- 225,009 of 225,009 callbacks, 0 xruns, 0 USB errors;
- reported latency in 2.75 ms / out 10.75 ms;
- the service idles at 0 ms CPU and about 2.5 MB private memory;
- the panel uses about 98 MB while open, and 0 when closed.

## 3. Development machine

The state of the developer's own PC (driver package numbers, device instance, which Windows audio setup is
active, toolchain paths) is kept in `docs/LOCAL-MACHINE.md`, which is git-ignored. Typical setup:

- **Toolchain:** Visual Studio 2026 (v18) with its bundled CMake (often not on `PATH`), the Windows SDK
  (no WDK needed), the .NET 10 SDK, and the Steinberg ASIO SDK in `third_party/asiosdk` (git-ignored).
- **Installed state after `installer\install.ps1`:** the UMC22 bound to WinUSB through our INF; the
  self-signed catalogue certificate ("CN=UMC22 Open Driver (local)") trusted in LocalMachine Root and
  TrustedPublisher; ASIO registered under `HKLM\SOFTWARE\ASIO\UMC22` and
  `HKLM\SOFTWARE\WOW6432Node\ASIO\UMC22` (CLSID `{8A01559B-15CB-479B-9BC2-6E51F876D6E7}`).
- **User data** is in `%APPDATA%\umc22\`: `settings.json`, `windows.json` (bridge devices), `scenes\`
  (not shown in the panel), `umc22svc.log`, `panel.log`, `diagnostics.txt`.
- **Admin:** anything that touches drivers or HKLM needs elevation (`Start-Process -Verb RunAs`). Never
  start `umc22svc.exe` elevated (lesson 6).

## 4. Git

The first commit is on the branch `initial-import` (2026-12-08); ask the user before committing. The
project is GPL-3.0 (the ASIO SDK's GPLv3 option) and is being prepared for GitHub as
`umc22-open-driver`; see [PUBLISHING.md](PUBLISHING.md).

`.gitignore` already excludes:
- `build/` and `build32/`;
- `third_party/asiosdk/`, because of the ASIO SDK licence;
- `BEHRINGER_2902_X64_2.8.40/`, which is proprietary;
- `backup/`;
- the generated `.cat` and `.cer`;
- the panel's `bin/` and `obj/`;
- `docs/LOCAL-MACHINE.md`, the developer's machine state.

## 5. Build and run cheat-sheet

```bash
# C++ (engine, service, ASIO DLL, tools, tests): Git Bash
C="/c/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"
"$C" -S . -B build -G "Visual Studio 18 2026" -A x64 && "$C" --build build --config Release
"$C" -S . -B build32 -G "Visual Studio 18 2026" -A Win32 && "$C" --build build32 --config Release --target umc22_asio asio_host_test
cp build32/bin/Release/umc22_asio32.dll build/bin/Release/     # the 32-bit DLL must sit next to umc22svc.exe
build/bin/Release/umc22_tests.exe

# Panel (WinUI 3, NativeAOT): needs vswhere on PATH for the AOT link step
export PATH="$LOCALAPPDATA/Microsoft/dotnet:/c/Program Files (x86)/Microsoft Visual Studio/Installer:$PATH"
dotnet publish src/panel/Umc22Panel.csproj -c Release -r win-x64 -p:Platform=x64 -o build/bin/Release/panel
```

**Rebuild gotchas:**
- Kill `umc22svc.exe` before relinking it: `taskkill //F //IM umc22svc.exe`.
- If the panel is open, its exe is locked. Rename it (`mv Umc22Panel.exe Umc22Panel.old$RANDOM.exe`) and
  then publish.

**Useful tools:**

| Command | What it does |
|---|---|
| `umc22_probe descriptors` | Reads descriptors through the hub (works with any driver bound). |
| `umc22_probe info` | WinUSB controls. |
| `umc22_probe tone` / `record` / `clock` / `latency` | Raw engine tests. Don't run them while the service owns the device. |
| `umc22_probe svc <request>` | One pipe request, e.g. `svc status`, `svc set mon.on 1`. |
| `umc22_probe shm` | Engine counters and meters straight from shared memory (works even if the pipe hangs). |
| `asio_host_test [--dll path] --seconds S --block N --rate R --tone dB --expect-loopback` | End-to-end ASIO test. Without `--dll` it uses the registered COM path. Run two at once to test multi-client. |
| `Umc22Panel.exe` with `UMC22_PANEL_SELFTEST=1` | Visits Home and every Settings page twice, writes `selftest: N failures` to `panel.log`, then exits. |
| `Umc22Panel.exe` with `UMC22_PANEL_START=<n>` | Opens Settings page *n* (0 Mixer … 5 Troubleshooting). |

## 6. Architecture map

```
DAW ─ umc22_asio(32).dll ─┐  shared memory Local\umc22.engine.v1 (ASIO buffers live here, zero copy)
                          ├─ events Local\umc22.go.N / done.N (one pair per client slot)
Panel (WinUI) ────────────┤  pipe \\.\pipe\umc22.v1 (control, text lines) + shm (meters, heartbeat)
                          ▼
umc22svc ── engine thread (per block: strip → clients → mix → dither → playback ring)
         └─ IsoEngine thread (WinUSB isoch I/O, MMCSS Pro Audio) ── winusb.sys ── UMC22
```

| File | What's in it |
|---|---|
| `src/usb/IsoEngine.cpp` | Stream setup **on its own thread**, capture-clocked wake-ups, full-ring restart, give-up reasons. |
| `src/service/AudioService.cpp` | `startEngineLocked`, `processBlock` (client waits, drift control), `cmd*` handlers, `onDeviceRemoval` (recovery). |
| `src/ipc/Shared.h` | Shared layout, with `static_assert`s so the 32-bit and 64-bit builds can't drift apart. |
| `src/panel/MainWindow.cs` | `BuildHome()`, `ShowHome` / `ShowAdvanced`, the Advanced page builders, `UpdateMeters` / `UpdateStatus`. |
| `src/panel/DeviceView.cs` | Device face drawing (no chassis: the rack unit is the chassis). Canvas 1460×360, cropped and inside a Viewbox. |
| `src/panel/Knob.cs` | Rotary knob control. |
| `src/panel/Controls.cs` | LevelMeter, HMeter, VuMeter, and ParamBinder (Slider / Toggle / Choice / Pill / Switch / Knob). |
| `src/panel/Theme.cs` | The analog look: palette, `Rack` / `RackUnit` / `Groove` (the Home rack), `Plate` (faceplate with screws), `Lcd`, `Legend`, `Lamp`, `HardButton`. |
| `src/service/WinBridge.cpp` | Windows audio bridge: endpoint listing and auto-pick, loopback capture plus silent keep-alive, cable render, default-device switch. |
| `src/dsp/DriftResampler.h` | Fill-level-steered Hermite resampler that joins two clocks (unit-tested). |

## 7. Hard-won lessons. Don't regress these.

1. **All isochronous I/O must be issued from a long-lived thread.** Windows cancels a thread's I/O when it
   exits, and WinUSB's isoch buffer registration dies with it, giving ERROR_INVALID_PARAMETER on every
   transfer. That is why `IsoEngine::start` runs `prepare()` on the engine thread.
2. **Select both alt settings before registering any isoch buffer.** Otherwise you get ERROR_BUSY.
3. **WinUSB fills iso OUT packets to wMaxPacketSize.** So 44.1 and 32 kHz playback use one packet per
   transfer. Only 48 kHz stereo (exactly 192 bytes) is batched.
4. **Recovery is a full ring restart** (abort, drain, requeue in order). Never resubmit a single transfer
   "ASAP". **ERROR_GEN_FAILURE (31) is transient**, not an unplug.
5. **A late client keeps getting the full wait** (80% of a block); only after 16 missed blocks in a row
   (paused or stopping) does it drop to 25%, and it is still waited on every block (`missed_[]`). A zero
   wait for late clients (the old `late_[]`) left a single-DAW setup muted for good after one CPU spike,
   until a buffer change restarted the engine (found 2026-12-08). The DLL sends `stop` *before* joining
   its thread.
6. **Never start umc22svc elevated.** It would create high-integrity shared objects that normal DAWs can't
   open.
7. **Panel pitfalls:**
   - Never add one UIElement to two parents. That was the 0x800F1000 "page failed to load" bug; the banner
     now lives outside the pages.
   - `EnableMsixTooling=true` is required, or `Umc22Panel.pri` isn't published and every templated
     control crashes.
   - Use `Theme.Brush` / `Theme.Style` lookups. Direct `Resources["key"]` casts throw under AOT.
   - Wrap dispatcher callbacks in `Guard`.
   - Call `ResetPageState()` *before* `build()`.
8. **Shell editing pitfall:** Python heredocs through the Bash tool turn `\\n` into real newlines and mangle
   backslashes. Use the Edit / Write tools for C/C# string literals, and forward slashes in MSBuild paths.
9. **No Behringer or MIDAS logo artwork** in the UI. Those are trademarks; the drawing uses text only.
10. **Every custom XAML element class must be `partial`**, including nested ones, whose outer class must
    then be `partial` too (`Theme.Lamp`). Otherwise NativeAOT has no CsWinRT interop for it and the panel
    dies about 4 s after the page shows (0xC000027B in Microsoft.UI.Xaml.dll, 0x80040111). It isn't
    caught by .NET handlers, and an incremental build shows no warning.
11. **No `HyperlinkButton.NavigateUri`** in this unpackaged app: it crashes inside XAML. Use a button with
    `Process.Start(url)`.
12. **The panel window title "UMC22 Control" is an interface.** The ASIO `controlPanel()` and the tray
    find an open panel by it (`FindWindowW(nullptr, …)`) and bring it to the front.
13. **The bridge thread does all WASAPI work.** The engine thread only touches the rings. Rings are
    allocated in `WinBridge::start()`, which runs before the engine thread exists, and are never reset
    while it runs (an epoch counter tells the engine to flush instead).
14. **A service restart while DAWs are attached:** the new process inherits the shared block, frees the
    stale slots and resets the counters. The DLLs see the state change, request an ASIO reset, and say
    hello again (verified with Voicemeeter). Hosts that reset without reloading the driver would keep a
    dead pipe; `PipeClient` doesn't reconnect.
15. **Live buffer change:** `SharedBlock.bufferChange` / `pendingBlock` sit in the padding before `meters`
    (layout unchanged). The DLL calls `kAsioResetRequest` when `bufferChange` moves and offers
    `pendingBlock` on re-open; `cmdStart` lets the engine restart at that size even while other clients
    still run. `pendingBlock` clears when it lands, after 10 s, on idle, and on force restart. Hosts with
    an older DLL loaded (Voicemeeter on 2026-12-07) ignore it. `set engine.block` only stores the
    preference, because the DLL sends it on every `createBuffers`.
15a. **Stale driver instances steal blocks (found 2026-12-08).** The go/done events are named by slot only.
    After a service restart, a host that still has the driver loaded (FL Studio, Voicemeeter) keeps waiting
    on its old slot's "go"; when another app gets that slot, the two alternate on the auto-reset event and each
    hears every other block (asio_host_test: exactly half the callbacks, 0 xruns). The DLL now checks
    `ClientSlot.pid` after each "go": not ours = hand it back, request a reset, and stop. Hosts that loaded an
    older DLL still need a restart once.
16c. **ASIO input list (2026-12-08):** the DLL offers only In 1 / In 2 by default; `loopback.on` (default now
    off) adds the loopback pair, `daw.both` adds the other version (FX or raw). `inMap_` maps ASIO channel to
    shared input (still zero copy). Meters 2/3 are now the DAW mix (they were loopback, a copy of out); Home shows
    DAW / Computer / All needles with a readout. `asio_host_test` needs `loopback.on 1`.
16b. **MONO never mixes the inputs** (2026-12-08). `input.mode` only places each input (centre or its own side)
    in the monitor mix (overrides `mon.pan`) and the B bus (`Mixer::inputsToStereo`). Meters, ladders and ASIO
    channels always carry each physical input alone. Default: both centred.
16a. **Who gets the FX (2026-12-08):** `daw.raw` (default on) gives ASIO 1/2 the dry inputs and 5/6 the channel strip
    ("In 1 FX"); the DLL reads it once in `init` for the channel names. The B bus (Windows mic) gets the FX unless
    `route.in.b.raw`. The user wants: DAW dry, computer apps with FX. Trim (the drawn GAIN knobs) is on the FX path only.
    **One VB-CABLE can't be both** computer sound and the mic: apps that pick "CABLE Output" then hear the desktop
    (the user's Valorant echo). The mic needs VB-CABLE A+B; the panel says so and names the device to pick.
16. **Shared layout v2** (2026-12-07): `Local\umc22.engine.v2`, `kVersion` 2, 6 ASIO inputs (5/6 raw),
    10 meters (8/9 = B bus). The DLL says `hello2`; a plain `hello` (a v1 DLL still loaded in a host) is
    refused with "restart this application". On start, the service marks any v1 block as stopped so
    those hosts request a reset instead of going silent. Routing (A = UMC22 out, B = Windows mic cable)
    is in `processBlock`, using `route_` smoothed gains. See protocol.md → Routing.
17. **One VB-CABLE has several outputs** ("CABLE Input", "CABLE In 16ch") that feed the same "CABLE
    Output". `sameCable()` in WinBridge keeps the B bus off the playback cable.
18. **`FrameworkElement.Parent` is null** for an element that isn't in the live tree yet. Don't navigate
    up from a freshly built element.
19. **Testing from PowerShell 5.1:** there is no `Environment.TickCount64` (use `TickCount`), and `$null`
    passed to a `string` P/Invoke parameter arrives as `""` (use `[NullString]::Value`).
20. **Sudden silence until a restart (found 2026-12-19).** When the USB thread woke later than the playback
    queue at the host (24 ms at block 2048; waits of 23–37 ms were logged since 2026-12-15, cause outside
    the driver), the queue ran dry and the playback stream then failed on *every* refill, for good. Each
    ring restart threw away audio already taken from the playback ring, so the output stayed silent
    (~1,000 engine xruns/s, nothing logged), and a force restart often fell straight back into it. The
    failure counter was shared, so each good capture transfer reset it and playback never escalated.
    Fixes: per-stream failure counters (playback stuck → reopen in ~20 ms, logged as "device lost …
    where 3"); playback queue = clamp(blockMs, wake+2, 48) ms; a playback low-water event as an extra
    wake source (no extra wake-ups while capture is on time); a 1 s watchdog that restarts the stream if
    engine xruns stay ≥100/s for 3 s; the service opts out of power throttling; the stop log line now
    has packet errors and playback restarts; status has `usbMaxWaitUs` / `playbackRestarts`.
    **Test:** suspend the service's highest-priority thread (the USB thread) for 30 ms five times a
    second. The old build went silent for good; the fixed one has 0 playback restarts at 30 ms and
    recovers from each stall at 55 ms.

21. **`umc22svc` muted in Windows' volume mixer = total silence (found 2026-12-23).** Windows keeps a mute
    per app and device, and applies it to loopback capture as well as render streams. Every status said
    "running" with 0 errors, and restarts changed nothing, while computer sound and the mic were digital
    silence. `Dir::unmuteSession()` in WinBridge checks its own mixer entry on open and once a second, undoes
    a mute or a zero volume, and logs it. What muted it is unknown (Chrome and system sounds were muted on
    the same endpoint). **Shared-memory meters freeze while the panel is closed** (`umc22_probe shm` then
    shows stale peaks; look at "heartbeat age").
22. **Playback queue floor (2026-12-23, not yet seen working on the device).** At block 128 only 6 ms is
    queued, and stalls of 6-9 ms lost the stream up to 18 times a day ("where 3, error 87"). After such a
    loss `onDeviceRemoval` raises `minQueueMs_` to 12, then 24 ms, until the service restarts. "where 1,
    error 31" (capture) is a different failure and still open; the stream recovers by itself.

## 8. Hardware truths (corrected during the project)

- 16-bit, 48 kHz maximum.
- Input 1 is an XLR/TRS combo; input 2 is hi-Z.
- **+48 V phantom exists** (rear switch).
- **DIRECT MONITOR is a push button.**
- Gain, Output, Direct Monitor and +48 V are all analog. Software can't read or change them.
- Over USB, the only controls are feature unit 3: playback mute and per-channel volume, -127..0 dB in
  1 dB steps.
- The panel's CLIP / -6 / -30 ladder is computed from engine levels, following the user's reference sheet.
  The physical unit has CLIP/SIG lights.

## 9. Open items and candidate next steps (ask the user which)

1. **Real-world DAW test.** FL Studio is installed: select "UMC22" and record and play. Not done yet.
2. **Commit to git**, once the user agrees.
3. **Start with Windows:** the user toggles it, or ask permission to write the HKCU Run key.
4. **Measured latency:** OUT L → IN 1 cable, then `umc22_probe latency`.
5. **Windows audio and ASIO at the same time: done via a borrowed virtual device** (`WinBridge`).
   Next: the user installs VB-CABLE (A+B for the mic too), closes Voicemeeter, then in the panel turns
   on Windows audio and presses "Make Windows' default output". A virtual device of our own would need
   a Microsoft-signed kernel (ACX/SysVAD) driver.
6. **Release packaging:** `installer\build-release.ps1` packs `out\UMC22-Open-Driver-Setup-<version>.exe`
   (Inno Setup, `installer\umc22.iss`). Each PC signs the catalogue with its own certificate and deletes the
   key before trusting it. Installed on the developer's PC on 2026-12-26: Windows accepted the per-PC signature
   and FL Studio, computer sound and the mic worked. Not tested on a clean PC. The exe is unsigned
   (SmartScreen warning).
7. **Plugging into another USB port means rebinding** (*Settings → Driver mode → ASIO mode*). This could
   be automated: the service could detect an unbound `08BB:2902` and offer to bind it.
8. **Panel memory** is about 98 MB against a 60 MB target (WinUI baseline). Options: lazy-build the
   Advanced view, or trim it further.
9. **Never captured:** a USBPcap trace of the old driver, and the HID interface (EP 0x85). Whether the
   UMC22 wires any HID buttons is unknown.
10. **No update check yet:** there is no release feed.
11. **ARM64** build of the C++ parts, which hasn't been tried.
12. **Stream errors under a busy DAW (re-diagnosed 2026-12-08, fix awaiting a real FL Studio session).**
    Isolated tests at 44.1 kHz are clean: umc22_probe input-only, output-only and duplex for 20 s, duplex
    for 40 s under full normal-priority CPU load, and the service with asio_host_test and the Windows
    bridge for 60 s at 44.1 and 48 kHz, all with 0 USB errors. The failures (error 31 on capture transfers,
    up to ~3,900 ring restarts in 10 min) happened while FL Studio ran a heavy project, mostly at 44.1 kHz,
    so the rate correlation was probably load. Cause: the USB thread ran at MMCSS Pro Audio / HIGH, the same
    level as a DAW's audio threads, and was starved past the end of its 16 ms capture queue. Fix: the USB
    thread now runs at AVRT_PRIORITY_CRITICAL and the capture ring holds about 48 ms (no latency cost).
    If errors persist in FL Studio, next: a deeper playback queue, or running the device at 48 kHz always.
    Earlier note (before the re-diagnosis):  The log since 2026-12-07 shows 43
    device-lost events at 44.1 kHz against 1 at 48 kHz (about 10x more per block), with up to ~100 ring restarts
    in 10 minutes at 2048 samples; first failure is a *capture* completion with error 31. The buffer size makes no
    difference (this is below the DAW buffer). The panel marks 44.1 kHz with a warning; the user was told to run FL
    Studio at 48 kHz. Candidate fixes: run the device at 48 kHz always and resample 44.1 kHz clients in the
    engine, or find why capture fails while playback uses one-packet transfers.
    Old note:  (found 2026-12-07, before this session's changes).** FL Studio and
    Voicemeeter run at 44.1 kHz / 512. There, the log shows "device lost: reason 5 … first failure where
    1, error 31" and an automatic stream recovery every 1–3 minutes (one short gap each). 48 kHz was
    clean in earlier 5-minute runs. Look at the 44.1 kHz single-packet playback path in `IsoEngine`.
    Workaround: run the DAW at 48 kHz.
13. **Engine CPU depends on timer resolution.** Idle engine (monitoring only) measured about 134 ms/s;
    the same engine plus the Windows bridge measured about 23 ms/s. The bridge's high-resolution waitable
    timer seems to make the IsoEngine waits cheaper. Worth checking how IsoEngine waits.
14. **Panel single instance.** The DLL and the tray reuse an open panel, but starting `Umc22Panel.exe`
    twice by hand still opens two.
