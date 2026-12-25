# UMC22 Open Driver

**A free, open-source, low-latency ASIO driver and control panel for the Behringer U-PHORIA UMC22 on
Windows 10 and 11.** It replaces Behringer's unmaintained 2009 driver (`BEHRINGER_2902_X64_2.8.40`)
with a modern engine: multi-client ASIO, a channel strip with noise gate, compressor and EQ, computer
sound and ASIO at the same time, and your mic with effects in Discord, Valorant or OBS. No Voicemeeter
needed.

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
![Platform: Windows 10/11 x64](https://img.shields.io/badge/platform-Windows%2010%20%7C%2011%20x64-0078D6)
![Device: Behringer UMC22](https://img.shields.io/badge/device-Behringer%20UMC22-555)

![The control panel: a rack with the UMC22, the mic effects and the meters](docs/images/overview.png)

> Not affiliated with or endorsed by Behringer or Music Tribe. See [Trademarks](#licence-and-trademarks).

## Why

The UMC22's official driver, *BEHRINGER USB AUDIO 2.8.40*, dates from October 2009. It is a generic
driver for the TI PCM2902 chip, written for Windows Vista, 7 and 8, with no effects and no mixer (see the
[comparison](#compared-with-behringers-driver-2840) below). This project gives the same hardware:

- **Lower, steadier latency.** Down to 32-sample buffers, measured at 0 dropouts in 5-minute runs at 48 kHz.
- **Several music apps at once** (FL Studio, Reaper, Ableton Live, Cubase, …), each with its own fader.
- **Computer sound next to ASIO.** Browser, games and system sounds keep playing through the UMC22
  while your DAW runs.
- **Your mic in games and calls, with effects.** Low cut, noise gate, compressor and EQ go to
  Discord, Valorant or OBS. Your DAW still records the clean input.
- **A control panel that looks like the hardware.** The knobs and buttons on the drawing work.
- **Very light.** 0% CPU when idle, about 1% while streaming. No kernel code at all.

## Compared with Behringer's driver 2.8.40

| | Behringer USB Audio 2.8.40 | UMC22 Open Driver |
|---|---|---|
| **Released** | October 2009 (made by usb-audio.de), not updated since | 2026, open source (GPL-3.0) |
| **Made for** | Windows Vista, 7 and 8, 64-bit | Windows 10 and 11, 64-bit |
| **Kernel code** | Two kernel drivers (`busb2902.sys`, `busbwdm.sys`) | None: Microsoft's own WinUSB driver plus a user-mode service |
| **ASIO** | 32 and 64-bit | 32 and 64-bit; several apps at once (up to 8), each with its own fader |
| **Buffer size** | "Performance mode" presets | Any size from 32 to 2048 samples, changed live from a dropdown |
| **Hearing yourself** | Input monitor on/off | Software monitoring with level and pan, through the effects |
| **Output controls** | Mute | Hardware volume, mute, dim, mono, left/right swap, safety limiter |
| **Effects on the inputs** | None | Low cut, noise gate, compressor and 3-band EQ per input |
| **Computer sound** | Its own Windows playback device | Mixed next to ASIO through a Windows device, with its own level and mute |
| **Mic for Discord or games** | Its own Windows recording device, without effects | Your mic with effects through VB-CABLE, while the DAW records the clean input |
| **Meters and diagnostics** | Latency readout | Input meters, VU meters with dB readouts, dropout counter, one-click diagnostic report |
| **USB port** | Installs only on the port used during setup | Also tied to one port (the UMC22 has no serial number); one button rebinds a new port |
| **Going back** | Uninstall with its `Setup.exe` | One-click switch between this engine and Windows' own driver; the old driver is backed up |

<sub>The 2.8.40 column comes from that package's readme, INF files and ASIO control panel; it is not a
benchmark. Both drivers support the same hardware limits: 16-bit, up to 48 kHz.</sub>

## Features

| | |
|---|---|
| **ASIO driver "UMC22"** | 64-bit and 32-bit. Buffers 32–2048 samples, 32 / 44.1 / 48 kHz. Multi-client: up to 8 apps at once. By default the DAW sees only *In 1* and *In 2*, so picking the mic is simple. |
| **Clean DAW, processed apps** | The DAW records the dry inputs. The effects go to computer apps and your monitoring. Optional extra inputs: the effected version (*In 1 FX / In 2 FX*) and loopback ("what you hear"). |
| **Mic FX** | Per input: low cut, noise gate (noise reduction), compressor, 3-band EQ, trim and polarity. Stages that are off cost nothing. |
| **Working faceplate** | GAIN (digital trim), DIRECT MONITOR (hear yourself, with a level knob), OUTPUT (hardware volume), MUTE, DIM, and MONO per input. Live CLIP / -6 / -30 lights. |
| **Computer sound** | Windows sound through the UMC22 next to ASIO, with level, mute and a "who hears what" mixer. One-click setup. |
| **Mic for apps** | Your mic (with FX) as a microphone that Discord, Valorant, Zoom or OBS can pick. The panel names exactly which device to choose. |
| **Monitoring and output** | Software monitoring, hardware volume / mute / dim (no CPU cost), mono and swap checks, safety limiter, TPDF or noise-shaped dither to 16-bit. |
| **Meters** | Needle VU meters for DAW, computer and everything you hear, each with an exact dB readout. |
| **Status at a glance** | Sample rate, buffer size (a dropdown, changed live), latency, connected apps, dropouts. One-click restart and diagnostic report. |
| **Plain-language settings** | Mixer, Mic & instrument, Speakers & headphones, Computer sound, General, Troubleshooting. |

<table>
<tr>
<td><img src="docs/images/computer-sound.png" alt="Computer sound settings with the one-click setup" /></td>
<td><img src="docs/images/mic-and-instrument.png" alt="Mic and instrument settings" /></td>
</tr>
<tr>
<td align="center">Computer sound: one-click setup</td>
<td align="center">Mic & instrument: who gets the effects</td>
</tr>
</table>

## Quick start

You need administrator rights once.

1. **Plug in the UMC22.**
2. **Run the setup exe** from the [Releases](https://github.com/danieltaberna/umc-open-driver/releases) page
   (currently a beta). If SmartScreen appears, choose *More info → Run anyway*. If you
   [built it yourself](#build), run `installer\install.ps1` as administrator instead. Either one:
   - backs up the Behringer driver to `backup\` (it stays installed, so you can switch back);
   - trusts a certificate for the driver catalogue;
   - binds the UMC22 to Microsoft's WinUSB driver ("ASIO mode");
   - registers the ASIO driver as **"UMC22"**;
   - starts the background service at sign-in.
3. **Unplug and replug the UMC22** if setup asks, or if it doesn't show up. The same goes for switching
   between ASIO mode and Windows mode.
4. **In your DAW, choose the ASIO driver "UMC22"** and, for now, **set the sample rate to 48 kHz**
   (see [Known issues](#known-issues)).

Open the control panel from the tray icon, or from your DAW's ASIO settings ("control panel").

### Computer sound and a mic for Discord or games

The panel connects Windows to the UMC22 through Windows audio devices. In **Settings → Computer
sound**, pick one of two one-click setups:

| Setup | What you need | How it works |
|---|---|---|
| **Simple · free** (recommended) | The free [VB-CABLE](https://vb-audio.com/Cable/) | Windows plays into your PC's built-in output (muted automatically while this runs) and the engine captures it. Your VB-CABLE carries the mic. In your apps, pick **"CABLE Output"** as the microphone. |
| **Virtual cables** | VB-CABLE plus a second cable (e.g. VB-CABLE A+B) | Windows plays into one cable and your mic goes into the other. |

The **To apps** screen on the overview always says which microphone to pick, or what is missing.

### Switching back to Behringer's driver

- **ASIO mode** runs this engine: every feature, lowest latency.
- **Windows mode** hands the UMC22 back to Windows' own class driver.

Switch in the tray menu or in **Settings → General → Driver**. Each switch asks for administrator
approval. To uninstall, use Windows Settings → Apps. If you installed with the script, run
`installer\uninstall.ps1` as administrator; add `-RestoreBehringer` to
reinstall the old driver from the backup.

## FAQ and troubleshooting

**I hear a short click or crackle now and then.**
Set your DAW to **48 kHz**. At 44.1 kHz the UMC22's USB stream can still drop out now and then. The
driver now recovers in about 25 ms, so you hear a click rather than a second of broken sound, but
48 kHz is the cleanest. The status strip marks 44.1 kHz with ⚠. If it also happens at 48 kHz with a
small buffer, choose a bigger one: the PC isn't keeping up.

**The sound suddenly goes silent.**
Two causes of this are fixed: the USB stream getting stuck until a restart, and `umc22svc` being muted in
Windows' volume mixer (the driver now unmutes itself within a second). Update to the latest version.
If it still happens, press **RESTART** on the overview and send us the diagnostic report.

**Valorant / Discord hears my computer sound or an echo instead of my mic.**
The app is using the cable that carries computer sound. Choose the device the **To apps** screen
names (with the "Simple · free" setup, that's **CABLE Output**). If the screen says *Needs a 2nd
cable*, press **Use this** on **Simple · free**.

**Computer sound is muffled.**
Turn off **Audio enhancements** and **Spatial sound** for the output computer sound plays into
(Windows Settings → System → Sound → that device). Laptop speaker tuning is meant for tiny speakers.

**My DAW lists lots of inputs (mono, stereo, FX, loopback).**
By default the DAW only sees *In 1* and *In 2*. The extra pairs are switches under **Settings → Mic
& instrument → Inputs your DAW can choose**. Restart the DAW's audio after changing them.

**Is the UMC22 stereo or mono?**
It has two mono inputs (input 1: mic / line, input 2: instrument), sent over USB as one stereo
pair. **MONO** on each input puts it in the middle for monitoring and apps; the DAW always gets
each input on its own.

**I plugged it into another USB port and it's gone.**
The UMC22 has no serial number, so Windows ties the driver to the port. Press **Use the UMC22 with
this app** in **Settings → General** once.

**Where are the settings and logs?**
In `%APPDATA%\umc22\`: `settings.json`, `windows.json`, `umc22svc.log`, `panel.log`. **Settings →
Troubleshooting → Create diagnostic report** collects everything for a bug report.

## Hardware facts

Measured on the real device; more in [docs/hardware.md](docs/hardware.md).

| | |
|---|---|
| Chip | TI PCM2902 (USB `08BB:2902`), USB 1.1 full speed, USB Audio Class 1.0 |
| Playback | 2 ch 16-bit, 32 / 44.1 / 48 kHz |
| Capture | 2 ch 16-bit, 48 / 44.1 / 32 / 22.05 / 16 / 11.025 kHz |
| Controls over USB | Output mute and per-channel volume (-127..0 dB, 1 dB steps) |
| Analog only | GAIN 1/2, OUTPUT, DIRECT MONITOR, +48 V phantom (rear switch): software can't read or set them |
| Not in hardware | 24-bit, above 48 kHz, firmware updates |

Other PCM2902 interfaces with the same USB ID (Behringer UCA202, UCA222, UFO202) may work too, but are
untested.

## Measured performance

On the developer's machine (UMC22, Windows 11):

| Buffer | Rate | Latency reported to the DAW | Dropouts (10 s) | Host CPU |
|---|---|---|---|---|
| 32 | 48 kHz | 2.1 ms in, 10.1 ms out | 0 | 0.6% |
| 64 | 48 kHz | 2.8 ms in, 10.8 ms out | 0 | 0.4% |
| 128 | 48 kHz | 4.1 ms in, 12.1 ms out | 0 | 0.6% |

- **5-minute stress test** at 64 samples / 48 kHz: 225,009 of 225,009 callbacks, 0 dropouts, 0 USB errors.
- **Idle:** the service uses no CPU and about 2.5 MB of memory. The panel exits fully when closed.
- **Loopback** is bit-exact (null-tested).
- To measure your real round trip, connect OUT L to IN 1 with a cable and run `umc22_probe latency`.

## Build

Requirements:
- Visual Studio 2026 with the C++ workload and the Windows SDK (no WDK needed);
- the .NET 10 SDK, for the panel;
- the [Steinberg ASIO SDK](https://www.steinberg.net/developers/) (2.3.4 or 2.3.5), unpacked into
  `third_party/asiosdk` (not committed; this project uses it under its GPLv3 option).

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release          # engine, service, ASIO DLL, tools, tests
build\bin\Release\umc22_tests.exe             # unit tests
cmake -S . -B build32 -G "Visual Studio 18 2026" -A Win32
cmake --build build32 --config Release --target umc22_asio   # 32-bit ASIO DLL for 32-bit hosts
powershell -File driver\sign.ps1              # sign the WinUSB INF catalogue (local certificate)
dotnet publish src\panel -c Release -r win-x64 -p:Platform=x64 -o build\bin\Release\panel
```

To build all of it and pack a setup exe in `out\`, run `installer\build-release.ps1` (needs
[Inno Setup 6](https://jrsoftware.org/isinfo.php)).

Copy `build32\bin\Release\umc22_asio32.dll` next to `umc22svc.exe`. The NativeAOT publish needs
`vswhere.exe` on `PATH` (it lives in `C:\Program Files (x86)\Microsoft Visual Studio\Installer`).

Developer notes, hard-won lessons and open items are in [docs/HANDOFF.md](docs/HANDOFF.md); the control
protocol is in [docs/protocol.md](docs/protocol.md).

## How it works

```
 DAW A ─┐ ASIO buffers live in shared memory (no copies)
 DAW B ─┤        ┌────────────── umc22svc ──────────────┐
        └──────► │ engine thread: FX → clients → mix    │ ◄── panel (pipe + shared meters)
 Windows ◄─────► │ Windows bridge: computer sound, mic  │ ◄── tray
                 │ USB thread: WinUSB isochronous I/O   │
                 └───────────────┬──────────────────────┘
                                 ▼  winusb.sys (Microsoft)
                               UMC22
```

- **No kernel code.** The UMC22 runs on Microsoft's signed `winusb.sys`. Everything else is user mode.
- The **USB thread** keeps capture and playback transfers queued; the capture stream is the clock.
- The **engine thread** wakes once per block, runs only the effects that are on, hands the block to
  every app, waits for them (bounded, so one stalled app can't glitch the others) and mixes.
- The **Windows bridge** captures computer sound and plays the mic into a cable through WASAPI, with
  a drift-locked resampler per direction.
- **When idle**, the streams stop 2 s after the last app leaves and the service sleeps.

```
src/usb/        WinUSB device, UAC1 descriptor parser, isochronous engine, packet scheduler
src/dsp/        parameters, channel strip, mixer, limiter, dither, drift resampler
src/service/    umc22svc: owns the device, engine thread, clients, Windows bridge, tray, control pipe
src/ipc/        shared-memory layout and pipe client shared by the service and the ASIO DLL
src/asio/       umc22_asio.dll (thin ASIO client) and asio_host_test
src/panel/      WinUI 3 control panel (C#, NativeAOT)
tools/          umc22_probe (diagnostics and tests), umc22_setup (driver binding)
driver/         WinUSB INF and catalogue signing
installer/      install / uninstall scripts
docs/           hardware facts, control protocol, developer notes, screenshots
```

## Known issues

- **44.1 kHz can still click.** The USB stream sometimes drops out and recovers in about 25 ms. Use
  48 kHz for the cleanest sound (a possible fix: run the device at 48 kHz and convert in the engine).
- **Windows needs a virtual cable for the mic.** Windows only lets kernel drivers create audio devices,
  and this project has none, so the mic for apps borrows VB-CABLE. A device of our own would need a
  Microsoft-signed kernel driver.
- **Self-signed driver catalogue.** The setup exe signs it with a certificate made on your PC and deletes
  the signing key before Windows trusts it. The exe itself is unsigned, so SmartScreen warns about it.
- **The panel uses about 90 MB while open** (WinUI 3's baseline). It uses nothing when closed.
- **Another USB port means rebinding** (see the FAQ).
- **No update check yet.** New versions appear on the Releases page.

## Contributing

Bug reports and pull requests are welcome; see [CONTRIBUTING.md](CONTRIBUTING.md). For audio problems,
attach the diagnostic report from **Settings → Troubleshooting**.

## Licence and trademarks

Licensed under the [GNU General Public License v3.0](LICENSE). It uses the Steinberg ASIO SDK under
that SDK's GPLv3 licence option; the SDK itself is not included.

*Behringer*, *U-PHORIA* and *UMC22* are trademarks of Music Tribe; they are used here only to say which
hardware this software is for. This project is not affiliated with, endorsed by or supported by
Behringer or Music Tribe. *ASIO* is a trademark of Steinberg Media Technologies GmbH. *VB-CABLE* and
*Voicemeeter* are products of VB-Audio Software. *Windows* is a trademark of Microsoft.

<sub>Keywords: Behringer UMC22 driver, BEHRINGER USB AUDIO 2.8.40 alternative, UMC22 ASIO driver, U-PHORIA UMC22 Windows 11 driver, UMC22 low
latency, UMC22 crackling fix, UMC22 noise gate, UMC22 Discord mic, UMC22 Valorant mic, Behringer ASIO
alternative, free ASIO driver, multi-client ASIO, Voicemeeter alternative, TI PCM2902, UCA202, UCA222,
WinUSB audio, USB audio interface driver.</sub>
