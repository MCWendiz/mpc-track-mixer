# Contributing

Thanks for helping. Bug reports, ideas, translation fixes and pull requests are all welcome.

## Reporting a bug

Open an [issue](../../issues/new/choose) and include:
- your MPC-HC version and whether it is 64-bit or 32-bit;
- where your LAV Filters come from (K-Lite, a standalone install, or none);
- the container and audio codec of the file (for example MP4 with AAC, or MKV with Opus);
- what you expected and what happened.

A log helps a lot. Close MPC-HC, then start it from a command prompt with logging turned on:

```bat
set TRACKMIXER_LOG=%USERPROFILE%\Desktop\trackmixer-log.txt
"C:\Program Files\MPC-HC\mpc-hc64.exe"
```

Reproduce the problem, close MPC-HC and attach `trackmixer-log.txt` to the issue. Adjust the MPC-HC path to where yours is installed.

## Fixing a translation

All interface text is in [`src/Lang.cpp`](src/Lang.cpp), one block per language, in the same order as the English block at the top. The setup's messages are in the same file.

- Keep `%d` (track number) and `%s` (version) in place, and keep each `\n` (line break).
- Keep the text short: mode names have to fit on buttons.
- `TRACKMIXER_LANG=<code>` shows the interface in a given language without changing MPC-HC's settings, for example `TRACKMIXER_LANG=de`.

## Pull requests

1. Fork the repository and create a branch.
2. Build with `build.bat` (see the README) and try your change in MPC-HC.
3. Open a pull request that says what changed and how you tested it.

Pull requests are reviewed and merged by the maintainer. Nothing is built from a pull request before it is merged. After the merge, GitHub builds the filters, and releases are published by the maintainer.

## License

By contributing you agree that your contribution is licensed under the MIT License of this project.
