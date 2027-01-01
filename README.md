<div align="center">

<img src="core/native/icon/poltergeist.svg" width="120" alt="Poltergeist ghost icon">

# Poltergeist

**A small native Windows program that lets Home Assistant operate your PC: unlock, lock, sleep, shut down, switch the power plan, start a game.**

English · [Deutsch](README.de.md)

[![Release](https://img.shields.io/github/v/release/allmightychaos/poltergeist)](https://github.com/allmightychaos/poltergeist/releases)
[![License: GPL-3.0](https://img.shields.io/github/license/allmightychaos/poltergeist)](LICENSE)
[![Windows](https://img.shields.io/badge/Windows-0078D4?logo=windows&logoColor=white)](#quick-start)
[![Home Assistant integration](https://img.shields.io/badge/Home%20Assistant-integration-18bcf2.svg)](https://github.com/allmightychaos/poltergeist-ha)

</div>

> [!NOTE]
> The program (tray menu, setup, settings) is in **English or German**, following the Windows display language of the signed-in user (German → German, anything else → English). Tested on Windows 11.

## Features

- **Light on resources:** about 10 to 13 MB RAM for the host and no measurable CPU while idle (measured on one PC). One exe of about 0.4 MB, written in C++.
- **No cloud:** Home Assistant talks to the PC directly over your local network.
- **Add-ons:** the core can do nothing by itself. Every function is an add-on (a zip) that you install from the tray, no restart needed.
- **Unlock from the lock screen** with your Windows Hello PIN, which is stored encrypted and never leaves the PC.

Powering the PC on stays the job of Home Assistant (Wake-on-LAN or a smart plug).

## Quick start

1. Download `Poltergeist-Setup.exe` and the add-on zips you want from [Releases](https://github.com/allmightychaos/poltergeist/releases). Open the setup.
2. Enter the **local IP address of Home Assistant**, click "Install" and confirm the Windows prompt. Only this address may reach the PC afterwards.
3. Tray icon (ghost next to the clock) → **"Add add-on…"** and pick the zips.
4. Only for `unlock`: tray icon → **"Unlock: Set PIN…"**. Real PINs are typed by you on your PC, nobody else sees them.
5. Tray icon → **"Copy connection code"** and paste it into the [Home Assistant integration](https://github.com/allmightychaos/poltergeist-ha).

Settings (HA address, add-ons on or off): tray icon → "Settings…". Poltergeist checks for new versions once a day and tells you in the tray and in Home Assistant; it installs only when you click "Install update" (releases are signed, an unsigned or older file is never installed). You can also run the new setup again, the HA address is kept.

## Add-ons

| Add-on | What it does |
|---|---|
| [`unlock`](unlock/) | Types the Windows Hello PIN on the lock screen. Off by default; storing the PIN turns it on. |
| [`power`](power/) | Lock, sleep (S3), shut down, log off. |
| [`powerplan`](powerplan/) | Switch the Windows power plan (`high`, `balanced`, `saver`) and report the active one. |
| [`gw2`](gw2/) | Starts the Guild Wars 2 launcher and clicks "Anmelden" ("Log in") and "Spielen" ("Play") by image recognition; the launcher can be set to German or English. It only operates the launcher, nothing inside the game. |

Not affiliated with Guild Wars 2 or ArenaNet.

![Poltergeist device in Home Assistant with buttons, a power plan select and indicators](https://raw.githubusercontent.com/allmightychaos/poltergeist-ha/main/docs/images/device.png)

## Details

<details>
<summary>Antivirus and SmartScreen</summary>

The exe is **not signed**, and it is a new, unknown program. Windows SmartScreen may warn, and a virus scanner may flag it by mistake (a scanner once flagged an early build with a generic detection). Such false alarms happen with small unsigned tools, but I cannot promise it will not happen to you.

If you decide to trust it, add an exception **only for the two files** `Poltergeist.exe` and `Poltergeist-Setup.exe`, and only if you trust where you got them. The source code is in this repository, so you can read it and build it yourself (see "Build it yourself" below) instead.

</details>

<details>
<summary>Security</summary>

> **Warning:** Add-ons that run as SYSTEM (`unlock` and others) have full rights on the PC. Install add-ons only from a source you trust. Never expose the port to the internet.

- Every call needs a **token** (header `X-Token`). Unlocking additionally needs a **one-time challenge** (valid for 30 s), so a captured unlock call cannot be replayed. At most one unlock call per 60 s.
- The firewall rule allows **only the one IP address** of Home Assistant on port 8766.
- The connection is plain **HTTP inside your home network**, not encrypted. Someone who can read that traffic sees the token (but never the PIN or the secret for unlocking).
- The PIN is encrypted with Windows DPAPI, readable only by SYSTEM and administrators, and **never goes over the network**. Only one PIN attempt per trigger, no retries (a wrong PIN counts for Windows Hello).
- The host runs as SYSTEM from `C:\Program Files\Poltergeist`, which only administrators can change.
- Kill switch: set `addons.unlock.enabled` to `false` in `C:\ProgramData\Poltergeist\config.json` (in a config from before 1.0 the section is called `plugins` until the next save), or use "Quit Poltergeist" in the tray.

</details>

<details>
<summary>Write your own add-on</summary>

An add-on is a folder with an `addon.json` and an exe (any language), shipped as a zip. The exe is called with the action name, answers with `<HTTP code> <JSON>` on its first stdout line, and gets its settings as environment variables. The full format is in [core/ADDONS.md](core/ADDONS.md). Labels shown in the English interface come from optional `_en` fields (`title_en`, `setup_en`, `setup_again_en`, `label_en`); without them the German text is shown.

</details>

<details>
<summary>Build it yourself</summary>

Needs Windows with Visual Studio 2022 (C++). Core: `core\build-native.ps1`. Add-ons: `build-addon.ps1` in each add-on folder (result: one zip each). Output goes to `%USERPROFILE%\poltergeist-build`. More in [core/README.md](core/README.md).

</details>

<details>
<summary>Uninstall</summary>

Windows Settings → Apps → Poltergeist → Uninstall. It asks whether to also delete settings (token, secret, stored PIN, logs), which cannot be undone. It removes the scheduled task, the firewall rule and the Start menu entry.

</details>

## Problems?

[Open an issue](https://github.com/allmightychaos/poltergeist/issues).

> [!WARNING]
> Never post your connection code, token or PIN in an issue, and keep them out of screenshots and logs.

## License

Copyright (C) 2026 allmightychaos. Licensed under the [GPL-3.0](LICENSE), without any warranty.

Poltergeist has been developed privately since October 2026; this repository is a cleaned, freshly created version, so its public history is short.
