# Changelog

## 0.1.0-beta (2026-12-26)

First public version.

### Engine and driver
- WinUSB isochronous engine for the UMC22: full duplex at 32 / 44.1 / 48 kHz, ring-restart recovery
  from USB errors, hot-plug.
- Background service (`umc22svc`) with up to 8 ASIO clients at once, idle stop with no CPU use, and an
  event log.
- 64-bit and 32-bit ASIO driver "UMC22", buffers 32–2048 samples, zero-copy shared memory.
- The DAW sees only *In 1* and *In 2* by default; the effected inputs and loopback are optional.
- The DAW records the clean inputs; the effects go to computer apps and monitoring.
- A music app that misses one deadline is no longer muted until the next buffer change.
- A driver left loaded in an app after a service restart no longer steals another app's audio.
- Fixed sudden silence that needed a restart (often more than one): the output now survives late
  USB wake-ups and recovers by itself when it can't.
- Small buffers: when the PC stalls for longer than the USB playback queue lasts, the driver now queues
  more from then on, instead of dropping out again and again.
- Builds with ASIO SDK 2.3.5 as well as 2.3.4.

### Effects and mixing
- Per input: trim, polarity, low cut, noise gate, compressor, 3-band EQ.
- MONO per input places it in the middle for monitoring and apps, without mixing the inputs together.
- Software monitoring, hardware volume / mute / dim, mono and swap checks, safety limiter, dither.

### Windows
- Computer sound through the UMC22 next to ASIO, and the mic (with effects) for Discord, Valorant or OBS.
- Fixed silent computer sound and mic when `umc22svc` was muted in Windows' volume mixer: Windows
  remembers that mute across restarts, so the service now undoes it within a second.
- One-click setups: *Simple · free* (built-in output, muted automatically while captured, plus one
  VB-CABLE for the mic) and *Virtual cables*.

### Control panel
- A 19" rack overview: a working UMC22 faceplate, a Mic FX unit, DAW / Computer / All VU meters with
  dB readouts, and a status strip with a buffer-size dropdown.
- Plain-named settings pages and a one-click diagnostic report.

### Setup
- A setup exe with an uninstaller. The driver catalogue is signed on each PC with a certificate of its own,
  and the signing key is deleted before Windows trusts it.
- Fixed switching to Windows mode, which failed with "no matching driver found".

### Known issues
- 44.1 kHz can still click when the USB stream drops out (it recovers in about 25 ms); use 48 kHz for now.
