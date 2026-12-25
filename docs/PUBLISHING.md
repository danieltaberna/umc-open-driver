# Publishing checklist

What to set when the repository goes public, so people searching for a UMC22 driver find it.

## GitHub repository settings

**Name:** `umc22-open-driver`

**Description** (shown in search results; keep under ~350 characters):

> Free open-source low-latency ASIO driver and control panel for the Behringer UMC22 on Windows 10/11.
> Multi-client ASIO, noise gate, compressor and EQ, computer sound next to ASIO, and your mic with
> effects in Discord or games. No Voicemeeter needed.

**Topics** (GitHub allows 20; these are the most searched):

```
behringer umc22 asio asio-driver audio-driver audio-interface windows windows-11 low-latency
usb-audio winusb pcm2902 daw audio mixer noise-gate voicemeeter-alternative vb-cable home-studio
winui3
```

**Social preview image:** upload `docs/images/overview.png` (Settings → General → Social preview).

## Creating the repository with the GitHub CLI

```powershell
gh repo create umc22-open-driver --public --source . --remote origin `
  --description "Free open-source low-latency ASIO driver and control panel for the Behringer UMC22 on Windows 10/11. Multi-client ASIO, noise gate, compressor and EQ, computer sound next to ASIO, and your mic with effects in Discord or games."
gh repo edit --add-topic behringer,umc22,asio,asio-driver,audio-driver,audio-interface,windows,windows-11,low-latency,usb-audio,winusb,pcm2902,daw,audio,mixer,noise-gate,voicemeeter-alternative,vb-cable,home-studio,winui3
git push -u origin main
```

## Before the first release

- [ ] Commit everything first: under the GPL, the tagged source must match the binaries.
- [ ] Run `installer\build-release.ps1` (needs Inno Setup 6). It builds, tests and packs `out\UMC22-Open-Driver-Setup-<version>.exe`.
- [ ] Install, use and uninstall it on a clean PC with a UMC22.
- [ ] Release notes from [CHANGELOG.md](../CHANGELOG.md).
- [ ] Check that no ASIO SDK file is in `out\stage` (only our binaries built against it).
- [ ] Attach the exe, with its SHA-256, to a GitHub release tagged `v0.1.0`.

## Where people look for this

Posting a short "I made a free driver for the UMC22" note with a screenshot helps search engines and
people find it: r/audioengineering, r/WeAreTheMusicMakers, r/FL_Studio, r/VALORANT tech support threads
about mic echo, and Behringer UMC22 driver threads on forums. Link to the repository, not a download.
