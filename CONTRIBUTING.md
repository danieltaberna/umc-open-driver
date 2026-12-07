# Contributing

Thanks for helping. This project is small and hardware-specific, so a little context goes a long way.

## Reporting a problem

1. Open the control panel → **Settings → Troubleshooting → Create diagnostic report**.
2. [Open an issue](../../issues/new/choose) using the bug template and attach the report.
3. Say what you were doing (DAW and its sample rate / buffer, computer sound on or off, which app
   used the mic) and what you heard (crackle, silence, echo, …).

The logs are in `%APPDATA%\umc22\` (`umc22svc.log`, `panel.log`) if you want to look first.

## Before you write code

- Read [docs/HANDOFF.md](docs/HANDOFF.md). Its "Hard-won lessons" section lists mistakes that already
  cost days (isochronous I/O threads, WinUSB packet sizes, NativeAOT pitfalls in the panel, …).
- [docs/protocol.md](docs/protocol.md) describes the service's control pipe, parameters and routing.
- [docs/hardware.md](docs/hardware.md) has what the UMC22 really does over USB.

## Ground rules

- **Low CPU and memory are requirements**, not nice-to-haves. Effects that are off must cost
  nothing; the engine thread never allocates or locks; the panel does no work while hidden.
- **No kernel code.** The device stays on Microsoft's WinUSB.
- **Keep the shared-memory layout stable.** `src/ipc/Shared.h` is shared by the service and every
  loaded ASIO DLL (32 and 64-bit); its `static_assert`s must keep passing.
- **Plain language in the panel.** It's for musicians and gamers, not audio engineers.
- **No Behringer or MIDAS logo artwork** in the UI. Product names in text are fine.

## Building and testing

See [Build](README.md#build). Before opening a pull request:

```powershell
build\bin\Release\umc22_tests.exe                                    # unit tests: all must pass
build\bin\Release\umc22_probe.exe svc "set loopback.on 1"
build\bin\Release\asio_host_test.exe --seconds 10 --block 64 --rate 48000 --expect-loopback
```

For panel changes, also run the self-test: start `Umc22Panel.exe` with `UMC22_PANEL_SELFTEST=1` and
check that `panel.log` ends with `selftest: 0 failures`.

## Pull requests

- One topic per pull request, with a short description of what changed and how you tested it.
- Match the surrounding code style. Comments explain *why*, not *what*.
- By contributing you agree that your work is licensed under the project's
  [GPL-3.0 licence](LICENSE).
