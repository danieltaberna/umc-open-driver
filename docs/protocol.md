# umc22svc control protocol

- **Transport:** named pipe `\\.\pipe\umc22.v1`, message mode, local clients only.
- **Format:** one request per message, as a single line of UTF-8 text. Each request gets one
  response message.
- **Responses:** start with `ok` (and an optional payload) or `err <reason>`.

The real-time path does not use the pipe. It uses the shared memory section `Local\umc22.engine.v1`
and the per-slot events `Local\umc22.go.<slot>` and `Local\umc22.done.<slot>`; see
[src/ipc/Shared.h](../src/ipc/Shared.h).

## Client lifecycle (used by the ASIO DLL)

| Request | Response | Notes |
|---|---|---|
| `hello2 <pid> <name>` | `ok slot=<n>` | Claims a client slot (up to 8). The older `hello` is refused, so a host still running a previous driver is told to restart. The service watches the process and frees the slot if it exits. |
| `start <slot> <rate> <block>` | `ok rate= block= inlat= outlat=` | Starts streaming. Fails with `err busy rate=.. block=..` if another running client uses different settings. |
| `stop <slot>` | `ok` | Stops this client. The engine idles 2 s after the last client stops, unless software monitoring is on. |
| `bye <slot>` | `ok` | Releases the slot. |

## Parameters

| Request | Response |
|---|---|
| `info` | `ok [{"id","min","max","def","unit"}, …]`. The unit is `dB`, `Hz`, `ms`, `bool`, `enum:a,b,c`, … |
| `params` | `ok {"id": value, …}` |
| `get <id>` | `ok <value>` |
| `set <id> <value>` | `ok <stored value>` (the value is clamped to its range) |
| `reset` | `ok`. Resets everything to the defaults. |

Parameter ids are listed in [src/dsp/Params.h](../src/dsp/Params.h), for example `in1.hpf.on`,
`mon.level`, `client3.mute`, `out.volume`, `engine.block`.

## Scenes, state and tools

| Request | Response |
|---|---|
| `scene list` | `ok ["name", …]` |
| `scene save <name>` / `scene load <name>` / `scene delete <name>` | `ok` |
| `status` | `ok {"state","device","rate","block","inLatency","outLatency","xruns","usbErrors","dspLoad","clients":[…]}` |
| `layout` | `ok {"size","state",…,"heartbeat","meters","meterStride","meterCount"}`. These are byte offsets into the shared block, so non-C++ clients don't have to mirror the struct. |
| `clear-clips` | `ok` |
| `mode asio` / `mode windows` | Rebinds the driver through an elevated `umc22_setup`. |
| `diag` | `ok <path>`. Writes a diagnostic report. |
| `save` | `ok`. Saves the settings now. They also save automatically 2 s after a change. |
| `buffer <n>` | `ok`, or `ok reset` when DAWs are running. Sets the buffer size now (a power of two, 32..2048). Running ASIO hosts are asked for a driver reset and re-open at that size; with no host, the engine restarts at it. `set engine.block` only stores the preference. |
| `restart` | `ok`. Force restart: reopens the USB device and restarts the engine and the Windows bridge with the same settings. Running ASIO clients keep their slots. Clears the dropout and USB error counters. |

The scene commands still exist in the service, but the panel no longer offers scenes.

## Windows audio bridge

The engine can play Windows audio and feed Windows apps while ASIO clients run. The parameters are
`win.on` (Windows playback into the mix), `win.level`, `win.mute`, `win.rec.on` (inputs to a cable) and
`win.via` (what Automatic picks for playback: 0 = a virtual cable, 1 = the PC's built-in output, captured by
loopback, which leaves a single VB-CABLE free for the mic).
While `win.on`, `win.rec.on` or `mon.on` is set, the engine runs without any ASIO client.

| Request | Response |
|---|---|
| `win list` | `ok [{"id","name","default"}, …]`: Windows' active output devices. |
| `win status` | `ok {"play":{…},"rec":{…}}`. Each has `state` (`off`, `starting`, `running`, `no-endpoint`, `error`), `id`, `name`, `rate`, `auto`, `drops` and `error`. `status` includes the same object as `"windows"`. |
| `win play <id\|auto>` / `win rec <id\|auto>` | `ok`. Chooses the device; `auto` picks one. Saved in `windows.json`. |
| `win default <id>` | `ok`. Makes that device Windows' default output (all roles). |

## Metering

Meters are computed only while the panel writes `GetTickCount64()` into `panelHeartbeatMs`, at
least once every 1.5 s. A closed or hidden panel therefore costs the engine nothing.

The meter indices are:
0. In 1
1. In 2
2. Loopback L
3. Loopback R
4. Out L
5. Out R
6. Windows audio L (before its fader)
7. Windows audio R
8. B bus L (the Windows mic)
9. B bus R

## Routing (Voicemeeter-style buses)

A is the UMC22 output, B is the Windows mic (rendered into a cable while `win.rec.on` is set).

| Source | to A | to B |
|---|---|---|
| Inputs | `mon.on` (software monitoring, processed) | `route.in.b`; `route.in.b.raw` sends them without the channel strip |
| Desktop (Windows bridge) | `route.win.a` | `route.win.b` |
| DAW (all ASIO clients) | `route.daw.a` | `route.daw.b` |

ASIO inputs: with `daw.raw` on (the default), 1/2 = the dry inputs and 5/6 = the inputs after the
channel strip ("In 1 FX"); with it off, 1/2 = after the channel strip and 5/6 = raw. 3/4 = loopback (bus A).
The DLL reads `daw.raw` once in `init`, so a host picks up a change when it re-opens the driver.

`input.mode` (default 1): which inputs MONO centres: 0 neither (a stereo pair, 1 left / 2 right), 1 both,
2 input 1, 3 input 2. The inputs stay separate mono channels (meters, ASIO); it only places them in the
monitor mix and the B bus. The panel shows it as two MONO buttons on the device drawing.
