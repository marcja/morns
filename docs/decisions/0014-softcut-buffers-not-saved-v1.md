# 0014. Softcut buffers aren't saved in v1; opt-in saving after v1

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.12 (D14)

## Context

Full softcut buffers are up to about 128 MB raw (2 × 2^24 float samples). norns doesn't persist them either.

## Decision

v1 doesn't save buffer contents in plugin state. After v1, a per-instance "Save audio with project" setting (off by default) stores only the buffer regions written since script load, FLAC-compressed, inside the CLAP state. v1 must already track written ranges and allow reading buffers off the audio thread.

## Consequences

- Project saves stay fast.
- Projects with live-sampled material don't fully restore until the setting exists.
- Storing in CLAP state keeps the audio with DAW project copies.

## Alternatives considered

- Always save full buffers: slow saves, huge projects.
- Sidecar files: lost by the DAW's collect-and-save.
