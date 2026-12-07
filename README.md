# UMC22 Open Driver

A modern, low-latency replacement for Behringer's unmaintained `BEHRINGER_2902_X64_2.8.40` (2009)
driver, built specifically for the **Behringer UMC22**. It also works with other TI PCM2902-based
interfaces such as the UCA202, UCA222 and UFO202, because they share the same USB ID.

- **ASIO driver** with multi-client support (several DAWs at once) and loopback inputs.
- **Software mixer and DSP**: a channel strip per input (trim, polarity, high-pass, gate, compressor,
  3-band EQ), software monitoring, a monitor controller (volume, mute, dim, mono, swap) and a safety
  limiter.
- **Windows audio and ASIO at the same time**: browsers, games and system sounds play through the
  UMC22 while your DAW uses ASIO, with Voicemeeter-style **A/B routing**. A is the UMC22 output, B is a
  Windows mic for Discord or OBS. The inputs, desktop audio and DAW can each go to A and/or B, and B can
  take the raw or the processed mic. ASIO offers both the processed inputs and the raw ones (inputs 5/6). This replaces
  Voicemeeter; it borrows a virtual audio device such as the free VB-CABLE (see below).
- **Control panel** (WinUI 3) in a "modern analog" style, with an **overview** and a **Settings** view:
  - The overview is one 19" rack with three units bolted to its rails. The top unit is a live drawing
    of the UMC22: its CLIP / -6 / -30 lights follow your real input levels, its **STATUS** light (where
    the unit has POWER) shows the engine state and opens Troubleshooting, and its **RESTART** and
    **SETTINGS** push buttons work. The middle unit holds the everyday controls: inputs, monitor,
    output (with needle VU meters) and computer sound. The bottom unit is an LCD strip with the
    session stats, where **‹ ›** change the buffer size live.
  - **Settings** has plain-named pages: Mixer, Mic & instrument, Speakers & headphones, Computer
    sound, General and Troubleshooting.
- **One-click mode switch** between ASIO mode and Windows mode (Windows' own driver instead of this engine).
- **No kernel code.** The device runs on Microsoft's signed `winusb.sys`. Everything else is user mode.
- **Built to be light.** It uses 0% CPU when idle, about 1% while streaming, and lower sample rates
  cost less.

## Hardware facts

These are measured from the real device; details are in [docs/hardware.md](docs/hardware.md).

| | |
|---|---|
| Chip | TI PCM2902 (USB `08BB:2902`), USB 1.1 full speed, USB Audio Class 1.0 |
| Playback | 2 ch 16-bit, 32 / 44.1 / 48 kHz, adaptive (rate set by data volume, no rate control) |
| Capture | 2 ch 16-bit, 48 / 44.1 / 32 / 22.05 / 16 / 11.025 kHz (one alt setting per rate) |
| Controls | Hardware mute and per-channel volume on the output (-127..0 dB, 1 dB steps) |
| Analog only | GAIN 1/2, OUTPUT, DIRECT MONITOR button, +48 V phantom (rear switch): software can neither read nor set them |
| Not in hardware | 24-bit, more than 48 kHz, firmware updates |

## Measured performance (this machine, UMC22)

| Buffer | Rate | Round trip reported to the DAW | Engine xruns (10 s) | Host CPU |
|---|---|---|---|---|
| 32 | 48 kHz | 2.1 ms in, 10.1 ms out | 0 | 0.6% |
| 64 | 48 kHz | 2.8 ms in, 10.8 ms out | 0 | 0.4% |
| 128 | 48 kHz | 4.1 ms in, 12.1 ms out | 0 | 0.6% |
| 256 | 44.1 kHz | 8.3 ms in, 19.2 ms out | 0 | 0.2% |

- **5-minute stress test** at 64 samples / 48 kHz: 225,009 of 225,009 callbacks, 0 engine xruns,
  0 USB errors, DSP load 0.33%.
- The service uses 0 ms of CPU over 10 s when idle, and about 2.5 MB of private memory.
- The 32-bit ASIO driver (`umc22_asio32.dll`, for 32-bit hosts) talks to the same service. It is
  built with `cmake -S . -B build32 -A Win32` and passes the same loopback test.
- The USB engine alone uses about 1% of one core at 48 kHz in full duplex.
- Loopback is bit-exact (it has been null-tested).
- The latencies above are computed by the driver. To measure your real round trip, connect a cable
  from OUT L to IN 1 and run `umc22_probe latency`.

## Install

You need administrator rights once.

1. **Build** (see below), or unpack a release into a folder.
2. **Run `installer\install.ps1` as administrator.** It does five things:
   - backs up the Behringer driver to `backup\` (it stays installed, so you can switch back);
   - trusts the driver catalogue's local certificate;
   - binds the UMC22 to WinUSB (ASIO mode);
   - registers the ASIO driver as **"UMC22"**;
   - enables the background service at sign-in.
3. **Unplug and replug the UMC22** once, if Windows asks for a restart.
4. **In your DAW, choose the ASIO driver "UMC22".**

To open the control panel, click the tray icon or choose "control panel" in your DAW's ASIO settings.

### ASIO mode and Windows mode

- **ASIO mode** runs this engine: lowest latency, every feature, several DAWs at once. Windows system
  sounds don't use the UMC22 in this mode.
- **Windows mode** hands the UMC22 back to Windows' own class driver, for browsers, games and calls.

Switch modes from the tray menu or from *Settings → Driver mode*. Each switch asks for administrator
approval.

### Uninstall

Run `installer\uninstall.ps1` as administrator. Add `-RestoreBehringer` to reinstall the old driver
from the backup.

## Using it

| Where | What |
|---|---|
| **DAW** | Driver "UMC22": inputs *In 1*, *In 2*, *Loopback L/R*; outputs *Out L/R*. Buffers 32–2048 samples, 32 / 44.1 / 48 kHz. |
| **Second DAW** | It also opens "UMC22" and follows the first DAW's sample rate and buffer size. Both play at once, and each gets its own fader in the panel. |
| **Loopback** | Record or stream "what you hear" (the final mix) through inputs 3/4. |
| **Tray icon** | Mute, dim, software monitoring, Windows audio, force restart, mode switch, start with Windows. |
| **DAW → ASIO panel button** | Opens this control panel (or brings it to the front). |
| **Panel overview** | Rack view: live device with STATUS light and RESTART / SETTINGS buttons, input meters, low cut, mono input, monitor knob, volume knob with mute/dim and VU meters, computer sound level, live buffer size. |
| **Panel → Settings → Mixer** | What you hear (mic & instrument, computer sound, music apps), levels, a fader per music app, monitor pan. |
| **Panel → Settings → Mic & instrument** | Channel strip for each input. Gain itself is set with the analog knobs. |
| **Panel → Settings → Speakers & headphones** | Hardware volume, mute and dim (no CPU cost), mono and swap checks, limiter. |
| **Panel → Settings → Computer sound** | Setup steps, which virtual device Windows plays to, making it Windows' output, and the UMC22 as a mic in other apps (what they hear, which cable). |
| **Panel → Settings → General** | Start-up, sample rate and buffer, expert options, driver mode, reset. |
| **Panel → Settings → Troubleshooting** | Quick fixes, live state, latency, dropouts, USB errors, and a one-click report. |

Settings live in `%APPDATA%\umc22\` (`settings.json`, and `windows.json` for the Windows audio devices). Logs are `umc22svc.log` and
`panel.log` in the same folder.

## Build

Requirements:
- Visual Studio 2026 with the C++ workload and the Windows SDK (the WDK is not needed);
- the .NET 10 SDK, for the panel;
- the Steinberg ASIO SDK unpacked into `third_party/asiosdk`. It is dual-licensed (Steinberg ASIO
  licence or GPLv3) and is not committed.

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release          # engine, service, ASIO DLL, tools, tests
build\bin\Release\umc22_tests.exe             # unit tests (descriptor, scheduler, DSP)
powershell -File driver\sign.ps1              # sign the WinUSB INF catalogue (local cert)
powershell -File installer\make-icon.ps1      # only when the icon design changes
dotnet publish src\panel -c Release -r win-x64 -p:Platform=x64 -o build\bin\Release\panel
```

The NativeAOT publish needs `vswhere.exe` on `PATH`. It lives in
`C:\Program Files (x86)\Microsoft Visual Studio\Installer`.

## Layout

```
src/usb/        WinUSB device, UAC1 descriptor parser, isochronous engine, packet scheduler
src/dsp/        parameters, channel strip, mixer, limiter, dither
src/service/    umc22svc: owns the device, engine thread, clients, tray, control pipe
src/ipc/        shared-memory layout and pipe client shared by the service and the ASIO DLL
src/asio/       umc22_asio.dll (thin ASIO client) and asio_host_test
src/panel/      WinUI 3 control panel (C#, NativeAOT): home screen, device drawing, knobs, advanced pages
assets/         app icon: umc22.svg (master), umc22.ico (rendered by installer/make-icon.ps1)
tools/          umc22_probe (recon / test / diagnostics), umc22_setup (driver binding)
driver/         WinUSB INF and catalogue signing
installer/      install / uninstall scripts
docs/           hardware facts, control protocol
```

## How it works

```
 DAW A ─┐ ASIO buffers live in shared memory (no copies)
 DAW B ─┤        ┌────────────── umc22svc ──────────────┐
        └──────► │ engine thread: strip → clients → mix │ ◄── panel (pipe + shared meters)
                 │ USB thread: WinUSB isochronous I/O   │ ◄── tray
                 └───────────────┬──────────────────────┘
                                 ▼  winusb.sys (Microsoft)
                               UMC22
```

- The **USB thread** keeps capture and playback transfers queued, and wakes about once per half
  block. The capture stream is the device clock; playback is refilled on the same wake-up.
- The **engine thread** wakes once per block. It runs only the DSP stages that are switched on, hands
  the block to every running client, waits for them (bounded, so a stalled DAW cannot glitch the
  others) and mixes.
- **When idle**, the streams stop 2 s after the last client leaves. The service then sleeps on events
  and uses no CPU.

## Status and limitations

- **Windows audio needs a virtual audio device.** Windows only gives audio devices to kernel drivers,
  and this project has none, so the bridge borrows one: install [VB-CABLE](https://vb-audio.com/Cable/)
  (free; VB-CABLE A+B for playback *and* microphone), pick it under *Settings → Computer sound*, and press
  *Make it Windows' output*. Windows audio adds about 30 ms of latency (fine for video and calls)
  and keeps the engine running (about 1% CPU) while it is on. A virtual device of our own would need a
  Microsoft-signed kernel driver.
- **Self-signed driver catalogue.** The installer trusts a locally generated certificate. Wide
  distribution would need proper signing.
- **No update check yet.** There is no release feed for it to check.
- **The control panel uses about 90 MB of private memory while open.** That is WinUI 3's baseline,
  and above the 60 MB target. It uses 0 when closed (it exits fully) and about 0.6% CPU while
  metering.
- **Plugging into a different USB port means rebinding.** The UMC22 has no serial number, so Windows
  ties the driver choice to the port. On a new port, use *Settings → Driver mode → ASIO mode* once.
