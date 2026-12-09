# MPC Track Mixer

A plugin for **MPC-HC** that plays several audio tracks of one file at the same time. The typical case is game sound plus microphone in NVIDIA or OBS recordings. Nothing is re-encoded and no extra files are created.

**[Download the latest release](../../releases/latest)**: one-click setup, or a zip for a manual install.

![Per-track volumes above MPC-HC's volume control](docs/popup.png)

## Features

- **Modes** in MPC-HC's *Play → Filters → Track Mixer* menu (also under *Filters* in the right-click menu):
  - **Off**;
  - **Mix all**;
  - **Mix selected**: tick the tracks that go into the mix.
- **Per-track volume.** While mixing, hover MPC-HC's volume control and a slider for every track opens above it:
  - drag to set the volume (0–200 %);
  - the mouse wheel changes it in 5 % steps;
  - double-click resets it to 100 %;
  - click a track's name to switch the track on or off.
- **Volumes are remembered by track name.** A "Microphone" track set to 70 % plays at 70 % in your next recordings too.
- **The mode is remembered per file.** It is stored in the file itself, in a few-byte NTFS alternate data stream `:MPCTrackMixer`. No files appear next to your videos, and the file's modification date stays the same. The stream moves with the file as long as it stays on NTFS.
- **Default modes for folders**, for example "D:\Recordings → Mix all". Add folders with a button or drag them in from Explorer.
- **The last chosen mode** applies to files that have neither their own mode nor a folder rule.
- **Settings window** (*Settings…* in the same menu): mode, tracks and volumes of the current file, and the folder list. The video keeps playing while you change things.
- **44 interface languages**, the same ones MPC-HC is translated into (see below).

![Settings window](docs/settings.png)

## Languages

Track Mixer speaks the language MPC-HC is set to (*View → Options → Player → Language*). If MPC-HC has no language saved, it follows Windows' display language. The setup uses the same language.

![The settings window in German, Japanese, Arabic and Chinese](docs/languages.png)

Supported: Arabic, Armenian, Basque, Belarusian, Bengali, Bosnian, Bulgarian, Catalan, Chinese (Simplified), Chinese (Traditional), Croatian, Czech, Danish, Dutch, English, Finnish, French, Galician, German, Greek, Hebrew, Hungarian, Indonesian, Italian, Japanese, Korean, Lithuanian, Malay, Polish, Portuguese (Brazil), Portuguese (Portugal), Punjabi, Romanian, Russian, Serbian, Slovak, Slovenian, Spanish, Swedish, Tatar, Thai, Turkish, Ukrainian, Vietnamese.

All translations live in one file, [`src/Lang.cpp`](src/Lang.cpp). If a phrase in your language sounds wrong, please fix it there and open a pull request. See [CONTRIBUTING.md](CONTRIBUTING.md).

## How it works

MPC-HC's splitter outputs only one audio track at a time. Track Mixer sits right after the audio decoder and decodes the other tracks itself. It uses the same LAV Splitter and LAV Audio as the player, in a separate hidden graph for each track. The decoded audio is added to the main track sample-accurately, including after seeking. Because the decoders are the player's own, the track order and timing match the player, and every format LAV supports works.

If LAV Filters are not registered on the system, Track Mixer falls back to Media Foundation and lines up its decoder delay against the main track automatically.

## Requirements

- Windows 10 or 11, MPC-HC 2.x ([clsid2/mpc-hc](https://github.com/clsid2/mpc-hc)), 64-bit or 32-bit, for example from K-Lite Codec Pack.
- Registered LAV Filters. K-Lite already includes them; otherwise install [LAV Filters](https://github.com/Nevcairiel/LAVFilters/releases). Without them the Media Foundation fallback still handles AAC, MP3, FLAC and the other formats Windows decodes.

## Install

**One click.** Download `MPC-Track-Mixer-<version>-Setup.exe` from [Releases](../../releases/latest) and run it. Close MPC-HC first; if it is open, the setup asks you to close it.
- It installs for your user only and needs no administrator rights.
- It ends with a "MPC Track Mixer is installed" message.
- The file is not code-signed, so Windows may show "Windows protected your PC". Click *More info → Run anyway*.
- To remove it: *Settings → Apps → Installed apps → MPC Track Mixer → Uninstall*.

**Manual.** `MPC-Track-Mixer-<version>.zip` contains:
- the filters `x64\TrackMixer.ax` and `x86\TrackMixer.ax`;
- `INSTALL.txt` with step-by-step instructions;
- short `install.cmd` and `uninstall.cmd` scripts you can read before running.

You can also add the filter in MPC-HC itself: *View → Options → External Filters → Add Filter… → Browse…*, pick `TrackMixer.ax`, then set it to *Prefer*.

**For administrators.**
- Silent install: `MPC-Track-Mixer-<version>-Setup.exe /silent`.
- Silent removal: `"%LOCALAPPDATA%\MPC Track Mixer\uninstall.exe" /uninstall /silent`.

## Build

You need Visual Studio 2022 or the Build Tools with the "Desktop development with C++" workload and a Windows SDK.

```powershell
.\build.bat            # x64 → bin\x64\TrackMixer.ax and bin\x64\harness.exe
.\build.bat x86        # 32-bit filter for 32-bit MPC-HC
.\make-release.ps1     # both filters, the setup and the zip → dist\
```

## Debugging and tests

- `TRACKMIXER_LOG=C:\path\log.txt` set before starting MPC-HC writes a log: the tracks found, the decoding path, seeks.
- `TRACKMIXER_LANG=<code>` forces an interface language, for example `de`, `ja` or `pt_BR`.
- `bin\x64\harness.exe <TrackMixer.ax> <file> <out.wav> <mode 0|1|2> [seek seconds] [menu|soloN|toggleN]` runs a file through the filter without the player and writes the result to a WAV file.
- To check sync, make a file whose second track is the first one inverted and mix them: a perfect match gives silence.
- `tests\offset.py test.wav reference.wav` prints the offset between two recordings in samples.

## Contributing

Bug reports, ideas, translation fixes and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

MIT, see [LICENSE](LICENSE). Includes the DirectShow base classes from [microsoft/Windows-classic-samples](https://github.com/microsoft/Windows-classic-samples) (MIT).
