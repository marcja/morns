# Bridge wake mechanism: measurements and recommendation (M0 exit b)

Measured 2026-12-17 for ticket #74 (ADRs 0005, 0020, 0021; DESIGN §5.2, §9.2, §9.5).
Bench: `just bench bridge --target bench/targets/bridge-m0.json` (`bench/bridge/`, PRs #71–#74).

**Result:** with the engine's work interval started and finished around every wake (DESIGN §5.2),
no mechanism reliably meets p99 < 100 µs at 128-frame host blocks. Without it, mach_sem and spin
meet it on every run, and os_sync meets it on the median. No configuration produced an xrun,
idle or under CPU load. Per the ticket, no mechanism is picked here. The choice is
Decision request [#90](https://github.com/marcja/morns/issues/90).

## Machine and conditions

- Apple M1 Pro (8 performance + 2 efficiency cores), 32 GB, macOS 27.2.1 (26B131).
  Machine id `apple-m1-pro.10c.macos-27.2.1`; the baseline is in `bench/baselines/`.
- Debug build (`build/`, as `bench/suites/bridge/run` configures it). The bench has no DSP, so
  optimization matters little; the round trip is scheduler latency.
- Load average **2.59 / 2.87 / 3.21** when the baseline run started, and 4.04 when it ended. Other
  Claude Code sessions were open (no builds), so this is "quiet", not idle. DESIGN §9.5 asks for
  no other agents; re-record with `--record-baseline` on a truly idle machine if the numbers
  will be compared closely.
- 7 runs; each value is the median of the 7 runs. Each scenario has 1100 wakes, 100 of them
  warmup (`--seconds 1 --min-timed 1000`). Budget: 35% of the host block (ADR 0021), 933 µs at h128.
- Mechanisms (`engine/bridge/wake.h`): `os_sync` (`os_sync_wait_on_address_with_timeout`,
  shared), `mach_sem` (`semaphore_timedwait`, ports handed over at spawn), `spin` (50 µs WFE spin, then
  os_sync). `wi`: the engine joins its own `AudioWorkIntervalCreate` interval and brackets each wake
  with `os_workgroup_interval_start`/`finish`. `nowi`: a time-constraint thread only.
- CPU load (`load`, h128 only; `bench/bridge/load.{h,cpp}`): one busy thread per performance core
  (8) at default priority, plus one thread that copies through a 64 MiB buffer. It runs from just before
  the host loop to just after it.

## p99 at 128-frame host blocks (M0 exit b)

Median p99 in µs, with [min–max over the 7 runs] where the runs straddle the 100 µs target:

| mechanism | wi | nowi | wi, load | nowi, load |
|---|---|---|---|---|
| os_sync | **105.8** [87–147] NOISY | 73.9 [71–104] NOISY | 21.6 | 16.8 |
| mach_sem | **93.5** [73–135] NOISY | 45.6 PASS | 17.6 | 10.1 |
| spin | **119.7** [70–145] NOISY | 62.2 PASS | 13.4 | 12.1 |

A second full run (the ticket's done-when, right after; load average 3.8 → 5.3) gave h128 wi p99
medians of os_sync **117**, mach_sem **75.9** and spin **71.3** µs, all NOISY again (runs on both sides of
100). Its nowi medians were os_sync 75.1 (NOISY), mach_sem 44.1 and spin 59.9 (PASS), and its load
values were 11–27 µs. The wi runs are bimodal (roughly 70–80 or 120–145 µs per run): CLPC's
placement decides each run. Only os_sync's wi median is over 100 in both runs, and no mechanism keeps every wi run under 100.

Xruns (`xruns_per_10k.<mechanism>.h128.<wi|nowi>.<idle|load>`): **0 for every mechanism, idle and
under load.** That holds across all 30 scenarios (33,000 wakes) of the baseline run.

## Full results (baseline run)

| scenario | p50 µs | p99 µs | max µs | xruns/10k | p99 status |
|---|---|---|---|---|---|
| os_sync.h32.wi | 51.6 | 105.4 | 145.1 | 0.0 |  |
| os_sync.h32.nowi | 38.0 | 54.2 | 64.0 | 0.0 |  |
| os_sync.h64.wi | 53.5 | 115.3 | 145.6 | 0.0 |  |
| os_sync.h64.nowi | 36.5 | 53.6 | 71.3 | 0.0 |  |
| os_sync.h128.wi | 53.7 | 105.8 | 147.2 | 0.0 | NOISY |
| os_sync.h128.wi.load | 15.5 | 21.6 | 26.5 | 0.0 |  |
| os_sync.h128.nowi | 43.5 | 73.9 | 99.3 | 0.0 | NOISY |
| os_sync.h128.nowi.load | 9.5 | 16.8 | 26.8 | 0.0 |  |
| os_sync.h512.wi | 102.2 | 159.1 | 173.7 | 0.0 |  |
| os_sync.h512.nowi | 70.8 | 128.1 | 149.2 | 0.0 |  |
| mach_sem.h32.wi | 41.4 | 98.1 | 129.4 | 0.0 |  |
| mach_sem.h32.nowi | 22.4 | 36.8 | 47.3 | 0.0 |  |
| mach_sem.h64.wi | 40.3 | 95.8 | 119.1 | 0.0 |  |
| mach_sem.h64.nowi | 22.0 | 37.6 | 51.0 | 0.0 |  |
| mach_sem.h128.wi | 49.6 | 93.5 | 133.7 | 0.0 | NOISY |
| mach_sem.h128.wi.load | 12.9 | 17.6 | 21.0 | 0.0 |  |
| mach_sem.h128.nowi | 25.7 | 45.6 | 56.0 | 0.0 | PASS |
| mach_sem.h128.nowi.load | 5.1 | 10.1 | 14.3 | 0.0 |  |
| mach_sem.h512.wi | 86.2 | 111.7 | 121.5 | 0.0 |  |
| mach_sem.h512.nowi | 46.9 | 80.0 | 94.9 | 0.0 |  |
| spin.h32.wi | 24.8 | 45.1 | 115.9 | 0.0 |  |
| spin.h32.nowi | 25.0 | 37.2 | 94.6 | 0.0 |  |
| spin.h64.wi | 28.2 | 49.0 | 92.3 | 0.0 |  |
| spin.h64.nowi | 24.6 | 38.8 | 141.2 | 0.0 |  |
| spin.h128.wi | 35.9 | 119.7 | 155.6 | 0.0 | NOISY |
| spin.h128.wi.load | 11.0 | 13.4 | 18.2 | 0.0 |  |
| spin.h128.nowi | 29.2 | 62.2 | 145.3 | 0.0 | PASS |
| spin.h128.nowi.load | 5.1 | 12.1 | 14.8 | 0.0 |  |
| spin.h512.wi | 55.5 | 114.8 | 167.4 | 0.0 |  |
| spin.h512.nowi | 54.1 | 102.5 | 182.0 | 0.0 |  |

Spin-only metrics: `fallback_pct` (host reply waits that outlasted the spin) is 0–5%;
`engine_fallback_pct` is 100%, as expected, because requests are a block apart.

## Why the work interval costs latency

From the PR #89 review (instrumented, isolated h128 runs). The work interval is used as
`AudioWorkInterval.h` describes for an app's own real-time thread. Joining the interval alone
measures the same as nowi. With the per-wake start/finish cadence, CLPC moves the thread to a faster
core or clock (the stub work drops from 5.4 to 0.8 µs). But the thread's wake-from-idle latency
doubles (mach_sem request-to-woken p50 12.9 → 24.3 µs, p99 27 → 57 µs), and `interval_start` adds
about 5.7 µs on the measured path. Tighter deadlines (20, 50 µs) and starting the interval off the
measured path do not recover it.

Under CPU load the effect disappears, and every configuration is 4–9× faster (p99 10–22 µs). With
every performance core busy, no core goes into deep idle, so the wake is a preemption, not
a wake-from-idle. Both the work-interval penalty and most of the idle latency come from core idle
and clock state, not from the wake primitive. A DAW playing audio sits between the two
cases, and is closer to "load" as the session gets heavier.

## Recommendation

**No mechanism is picked (ticket #74's rule).** os_sync with the work interval doesn't meet
p99 < 100 µs at h128 (median 105.8 µs), and no other mechanism meets it reliably with the
interval: mach_sem's median is 93.5 µs, but its runs straddle the limit. Without the interval, mach_sem
(45.6 µs) and spin (62.2 µs) pass on every run, and os_sync passes on the median (73.9 µs; one run
of 7 at 104 µs).

So ADR 0021 can't simply be said to stand, and the choice is Decision request
[#90](https://github.com/marcja/morns/issues/90). Its options:

- **A.** Keep start/finish per wake and change the target (for example, 0 xruns under load at the 35% budget).
- **B.** Join the work interval but don't start/finish it on each bridge wake. Join only, or
  bracket only real DSP work, re-measured in M1.
- **C.** Pipelined by default.
- **D.** mach_sem with start/finish.

This write-up recommends **B**, keeping os_sync (ADR 0021) as the mechanism, with mach_sem as the fallback if M1 measurements
with real scsynth load straddle the target. B meets the target as written and changes only DESIGN
§5.2's per-wake wording, not an ADR's core decision. Whatever is decided, the bridge has wide margin
against xruns: the worst p99 measured (159 µs, os_sync h512 wi) is about 4% of its 3.7 ms budget.
