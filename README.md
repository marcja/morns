# morns

monome [norns](https://monome.org/docs/norns/) as a macOS CLAP plugin: run norns scripts, unmodified, inside a DAW.

**Status:** design agreed (a few follow-up questions are open as Decision request issues); implementation starting with milestone H0 (agent harness). Nothing runs yet.

- Design: [`docs/DESIGN.md`](docs/DESIGN.md)
- How agents build it: [`docs/HARNESS.md`](docs/HARNESS.md)
- Script survey of the norns-community catalog: [`tools/survey/`](tools/survey/)

## Scope

- macOS on Apple Silicon, CLAP only (Bitwig, Reaper, FL Studio, Studio One and other CLAP hosts).
- Target: as many norns-community scripts as possible, measured nightly by a compatibility harness.

## License

GPL-3.0-or-later. morns builds on [monome/norns](https://github.com/monome/norns) and [SuperCollider](https://github.com/supercollider/supercollider), both GPL-3.0.

norns was initiated by @tehn (monome). morns is an independent project and is not affiliated with monome.
