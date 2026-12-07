# UMC22 hardware facts

Source: live descriptor dump via the parent hub (`umc22_probe descriptors`), 2026-12-07. The raw blob is
`tests/fixtures/umc22_config.bin`, and every fact below is asserted in `tests/test_descriptors.cpp`.

## Identity
| Field | Value |
|---|---|
| VID / PID | `08BB` / `2902` (Texas Instruments, PCM2902) |
| Strings | "Burr-Brown from TI" / "USB Audio CODEC", **no serial number** |
| USB | 1.10, **full speed** (1 ms frames), EP0 8 bytes, bcdDevice 1.00 |
| Power | bus-powered, 100 mA |
| Class | USB Audio Class **1.0** + HID |

Because there's no serial and the chip has generic strings, the UMC22 can't be told apart from other PCM2902 products (UCA202, UFO202, …). The driver identifies devices by port and treats any `08BB:2902` as supported.

## Topology (interface 0, audio control)
```
IT1 USB streaming (2ch) ──► FU3 ──► OT2 Speaker          playback
IT4 Microphone (2ch)    ───────────► OT5 USB streaming   capture
```
- **FU 3**: master **mute**, per-channel **volume** (ch1, ch2). It only exists on the playback path. The range (GET_MIN/MAX/RES) is still to be read once the device is on WinUSB.
- The capture path has **no** controls: input gain is the analog knob only.

## Playback: interface 1, EP 0x02 OUT, iso, **adaptive**
| Alt | Format | Rates | maxPacket |
|---|---|---|---|
| 1 | PCM 2ch 16-bit | 32000 / 44100 / 48000 | 192 |
| 2 | PCM 1ch 16-bit | same | 96 |
| 3/4 | PCM 2ch/1ch 8-bit | same | 96 / 48 |
| 5/6 | PCM8 (unsigned) 2ch/1ch | same | 96 / 48 |

- **No sampling-frequency control** on the endpoint (`bmAttributes` = 0). The PCM2902's SpAct PLL derives the DAC clock from the incoming data rate. So the playback rate is set purely by how many frames we send per 1 ms frame. *(This corrects the plan, which assumed `SET_CUR SAMPLING_FREQ`.)*
- Because the endpoint is adaptive, the device follows us. That means we can pace playback to any clock we choose (see "clocking").

## Capture: interface 2, EP 0x84 IN, iso, **asynchronous**
| Alt | Format | Rate | maxPacket |
|---|---|---|---|
| 1 / 2 | PCM 16-bit 2ch / 1ch | **48000** | 196 / 98 |
| 3 / 4 | 16-bit 2ch / 1ch | **44100** | 180 / 90 |
| 5 / 6 | 16-bit 2ch / 1ch | **32000** | 132 / 66 |
| 7 / 8 | 16-bit 2ch / 1ch | 22050 | 92 / 46 |
| 9 / 10 | 16-bit 2ch / 1ch | 16000 | 68 / 34 |
| 11 / 12 | 8-bit 2ch / 1ch | 16000 | 34 / 17 |
| 13 / 14 | 8-bit 2ch / 1ch | 8000 | 18 / 9 |
| 15 / 16 | 16-bit 2ch / 1ch (sync type "sync") | 11025 | 48 / 24 |
| 17 / 18 | 8-bit 2ch / 1ch (sync) | 11025 | 24 / 12 |

- **The sample rate is selected by choosing the alt setting.** There's one alt per rate and no frequency control.
- Async: packets vary in size around the nominal rate. For example, at 48 kHz maxPacket 196 = 49 frames, so packets are 47–49 frames. The host must use the actual length of every packet.

## HID: interface 3
Interrupt IN EP 0x85, 1-byte reports every 10 ms, report descriptor 31 bytes. The PCM2902 has pins for consumer-control keys (mute / vol+ / vol−). Whether the UMC22 wires them is still to be checked. If it does, the panel can map them to our monitor controller.

## Consequences for the driver
1. **Full-duplex rates: 32 / 44.1 / 48 kHz.** Capture-only rates (22.05 / 16 / 11.025 kHz) can be offered for input-only use, and they cost proportionally less CPU and bandwidth.
2. **Clocking ("implicit feedback").** The async capture packets tell us the device's real clock. In full duplex, the playback engine sends exactly as many frames per ms as capture delivered, so both directions stay locked to the device clock with zero drift, and no SRC is needed. In playback-only mode we fall back to a fractional scheduler (44.1 kHz = 9×44 + 1×45 per 10 ms).
3. **Mono alt settings** halve the USB payload for mono sources. This is a small but free efficiency gain.
4. **Bandwidth:** worst case 192 + 196 + 1 bytes/ms, far below what full speed can carry. Latency is bounded by 1 ms frames, so buffers of 32–64 samples are realistic.
5. **No hardware input gain, no 24-bit, no rates above 48 kHz.** These are hardware limits that the panel states plainly.

## Implementation notes (learned on the real device)
- **Full duplex works, but alt settings must come first.** WinUSB rejects alt-setting changes with
  ERROR_BUSY while any isoch buffer is registered on the device. So both alt settings are selected
  before either buffer is registered.
- **WinUSB sends isochronous OUT packets at full wMaxPacketSize.** Variable-size packets (44.1/32 kHz)
  are therefore sent as single-packet transfers. Only 48 kHz stereo (exactly 192 bytes = 48 frames)
  is batched.
- **The thread that issues isochronous I/O must outlive the stream.** Windows cancels a thread's I/O
  when it exits, and the isoch buffer registration goes with it. Every later transfer then fails with
  ERROR_INVALID_PARAMETER. All registration, priming and resubmission happens on the engine's own USB
  thread.
- **A stream that misses its frames needs a full restart.** Resubmitting a single transfer "ASAP" puts
  it out of order with the ones still queued, and the failures cascade. The engine aborts the pipe,
  drains it, and requeues the whole ring.
- **The ADC clock follows USB.** Capture packets are 48 frames at 48 kHz, and occasionally 47/49 over
  long windows. The service steers the playback ring with a one-frame drop/repeat when it drifts
  more than 2 ms.
- **Hardware volume range** (GET_MIN/MAX/RES on FU 3) is -128..0 dB in 1 dB steps.

## Still to capture (USBPcap, old driver)
- Exact control traffic on open, rate change, and volume/mute (GET/SET_CUR on FU3, wIndex `0x0300`).
- Whether the old driver does anything vendor-specific. None is expected: no vendor interfaces exist.
- HID report descriptor and whether any keys produce reports.
