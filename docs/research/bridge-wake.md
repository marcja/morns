# Bridge wake mechanism: measurements and decision (M0 exit b)

Measured 2026-12-18 for ticket #74 (ADRs 0005, 0020, 0021, 0028; DESIGN §5.2, §9.2, §9.5).
Bench: `just bench bridge --target bench/targets/bridge-m0.json` (`bench/bridge/`, PRs #71–#74).

**Result:** with the engine's RT thread joined to its own work interval and no per-wake
start/finish (`join`, option B of Decision request [#90](https://github.com/marcja/morns/issues/90),
recorded as ADR 0028), all three mechanisms meet p99 < 100 µs at 128-frame host blocks on every run.
os_sync stays the mechanism (ADR 0021), and mach_sem is the fallback. Starting and finishing the interval
around every wake (`wi`, DESIGN §5.2 before ADR 0028) does not meet it. No configuration produced an
xrun, idle or under CPU load.

## Machine and conditions

- Apple M1 Pro (8 performance + 2 efficiency cores), 32 GB, macOS 27.2.1 (26B131).
  Machine id `apple-m1-pro.10c.macos-27.2.1`.
- Debug build (`build/`, as `bench/suites/bridge/run` configures it). The bench has no DSP; the
  round trip is scheduler latency.
- **The baseline is provisional.** `bench/baselines/apple-m1-pro.10c.macos-27.2.1.json` says
  `"provisional": true`. The 1-minute load average was **1.39** (1.39 / 2.66 / 3.50) when the run
  started and 4.10 when it ended, because other Claude Code sessions were open. DESIGN §9.5 wants a quiet
  machine, and `bench.py` marks a baseline provisional at a 1-minute load of 1.0 or more. Its `"dirty": true`
  comes from an untracked harness log file present at the time; the measured code was commit 2507d26, unchanged.
  Re-record with `just bench bridge --target bench/targets/bridge-m0.json --record-baseline` on an idle machine.
- Ambient load moves these numbers a lot. In the PR #91 review's isolated h128 runs, mach_sem nowi p99
  ranged 14–45 µs (about 3–4×) with nothing changed but what else the machine was doing. So the
  run-to-run bimodality below (most visible in `wi`) is partly ambient load, not only CLPC placement.
- 7 runs; each value is the median of the 7, with [min–max] over the runs. Each scenario has 1100 wakes,
  100 of them warmup (`--seconds 1 --min-timed 1000`). Budget: 35% of the host block (ADR 0021),
  933 µs at h128.
- Mechanisms (`engine/bridge/wake.h`): `os_sync` (`os_sync_wait_on_address_with_timeout`, shared),
  `mach_sem` (`semaphore_timedwait`, ports handed over at spawn), `spin` (50 µs WFE spin, then os_sync).
- Work interval (`--work-interval`):
  - `wi`: the engine joins its own `AudioWorkIntervalCreate` interval and brackets each wake with
    `os_workgroup_interval_start`/`finish`.
  - `join`: it joins the interval and never starts or finishes it (ADR 0028; the M0 reference
    configuration, which carries the targets).
  - `nowi`: a time-constraint thread only.
- CPU load (`load`, h128 only; `bench/bridge/load.{h,cpp}`): one busy thread per performance core (8)
  plus one thread that copies through a 64 MiB buffer, from just before the host loop to just after
  it. **Caveat:** the load threads run at default priority, so the time-constraint bridge threads
  preempt them. This is the easy case. It shows that ordinary app load does not hurt the bridge, but it
  is not contention between real-time threads (other plugins' DSP, scsynth), which M1 should measure.

## p99 at 128-frame host blocks (M0 exit b)

p99 in µs, median [min–max over 7 runs]; PASS/FAIL/NOISY is the bench verdict against 100 µs where
there is a target (join only):

| mechanism | wi (start/finish) | **join** (M0 reference) | nowi | wi, load | join, load | nowi, load |
|---|---|---|---|---|---|---|
| os_sync | 144.0 [104–148] | 79.6 [64–82] PASS | 79.3 [68–106] | 22.2 [21–28] | 48.6 [41–52] | 15.4 [14–23] |
| mach_sem | 87.5 [64–133] | 48.2 [45–53] PASS | 46.3 [43–54] | 17.0 [16–27] | 31.4 [29–41] | 12.5 [10–18] |
| spin | 96.1 [61–147] | 58.6 [49–82] PASS | 60.3 [51–90] | 13.8 [12–19] | 25.2 [22–29] | 10.0 [9–18] |

Xruns (`xruns_per_10k.<mechanism>.h128.<wi|join|nowi>.<idle|load>`): **0 for every mechanism and
setting, idle and under load, in every run.** That covers all 45 scenarios (49,500 wakes).

Under CPU load, p99 is **10–49 µs** for every mechanism and setting. With every performance core
busy, no core goes into deep idle, so a wake is a preemption, not a wake-from-idle. Under load, join
(25–49 µs) is slower than nowi (10–15 µs) and also slower than wi (14–22 µs). The cause under load has not
been isolated. One possibility is that wi's start/finish deadlines help CLPC once the idle penalty is
gone, but nothing here tests that.

The ticket's done-when run (PR #91) ran at a much higher ambient load: 1-minute load 8.76 at the
start and 5.28 at the end, from other sessions. Its h128 join p99 medians were still under the target
on every run: os_sync 82.7 [72–94], mach_sem 48.4 [45–51] and spin 72.4 [57–84]. Xruns were 0 in all
45 scenarios. Its wi medians were os_sync 122.1, mach_sem 72.2 and spin 85.5; its nowi medians were
92.0, 50.3 and 64.8.

## Full results (baseline run)

| scenario | p50 µs | p99 µs | max µs | xruns/10k |
|---|---|---|---|---|
| os_sync.h32.wi | 48.6 | 113.9 | 145.7 | 0.0 |
| os_sync.h32.join | 36.7 | 68.5 | 104.5 | 0.0 |
| os_sync.h32.nowi | 41.3 | 55.5 | 67.7 | 0.0 |
| os_sync.h64.wi | 52.6 | 117.5 | 154.5 | 0.0 |
| os_sync.h64.join | 41.0 | 62.1 | 85.3 | 0.0 |
| os_sync.h64.nowi | 40.2 | 53.9 | 65.6 | 0.0 |
| os_sync.h128.wi | 61.7 | 144.0 | 148.6 | 0.0 |
| os_sync.h128.wi.load | 16.1 | 22.2 | 28.4 | 0.0 |
| os_sync.h128.join | 47.3 | 79.6 PASS | 93.9 | 0.0 |
| os_sync.h128.join.load | 27.4 | 48.6 | 76.1 | 0.0 |
| os_sync.h128.nowi | 45.5 | 79.3 | 94.0 | 0.0 |
| os_sync.h128.nowi.load | 10.0 | 15.4 | 19.1 | 0.0 |
| os_sync.h512.wi | 90.1 | 162.4 | 184.1 | 0.0 |
| os_sync.h512.join | 72.8 | 127.7 | 150.6 | 0.0 |
| os_sync.h512.nowi | 72.5 | 120.1 | 141.4 | 0.0 |
| mach_sem.h32.wi | 39.1 | 90.5 | 128.5 | 0.0 |
| mach_sem.h32.join | 24.0 | 48.8 | 73.3 | 0.0 |
| mach_sem.h32.nowi | 22.1 | 38.0 | 45.9 | 0.0 |
| mach_sem.h64.wi | 44.1 | 100.4 | 130.8 | 0.0 |
| mach_sem.h64.join | 24.8 | 53.8 | 83.9 | 0.0 |
| mach_sem.h64.nowi | 22.1 | 37.4 | 47.6 | 0.0 |
| mach_sem.h128.wi | 49.4 | 87.5 | 136.2 | 0.0 |
| mach_sem.h128.wi.load | 12.8 | 17.0 | 20.8 | 0.0 |
| mach_sem.h128.join | 29.8 | 48.2 PASS | 60.1 | 0.0 |
| mach_sem.h128.join.load | 21.3 | 31.4 | 49.8 | 0.0 |
| mach_sem.h128.nowi | 26.6 | 46.3 | 65.5 | 0.0 |
| mach_sem.h128.nowi.load | 5.7 | 12.5 | 17.3 | 0.0 |
| mach_sem.h512.wi | 58.8 | 112.8 | 133.0 | 0.0 |
| mach_sem.h512.join | 48.4 | 77.7 | 95.8 | 0.0 |
| mach_sem.h512.nowi | 47.0 | 77.0 | 94.3 | 0.0 |
| spin.h32.wi | 24.5 | 46.8 | 112.4 | 0.0 |
| spin.h32.join | 24.6 | 40.0 | 107.0 | 0.0 |
| spin.h32.nowi | 25.0 | 40.2 | 111.1 | 0.0 |
| spin.h64.wi | 27.8 | 45.9 | 113.3 | 0.0 |
| spin.h64.join | 25.5 | 41.0 | 90.5 | 0.0 |
| spin.h64.nowi | 24.9 | 45.3 | 140.8 | 0.0 |
| spin.h128.wi | 37.7 | 96.1 | 148.6 | 0.0 |
| spin.h128.wi.load | 11.0 | 13.8 | 21.1 | 0.0 |
| spin.h128.join | 30.0 | 58.6 PASS | 152.4 | 0.0 |
| spin.h128.join.load | 12.9 | 25.2 | 71.3 | 0.0 |
| spin.h128.nowi | 29.2 | 60.3 | 138.8 | 0.0 |
| spin.h128.nowi.load | 5.4 | 10.0 | 17.1 | 0.0 |
| spin.h512.wi | 65.4 | 130.9 | 192.0 | 0.0 |
| spin.h512.join | 52.7 | 105.6 | 179.5 | 0.0 |
| spin.h512.nowi | 52.8 | 104.0 | 181.8 | 0.0 |

Spin-only metrics: `fallback_pct` (host reply waits that outlasted the spin) is 0–1.5%, except
h512 wi at 26%. `engine_fallback_pct` is 100%, as expected, because requests are a block apart.

## Why per-wake start/finish costs latency

From the PR #89 review (instrumented, isolated h128 runs). With the per-wake start/finish cadence,
CLPC moves the thread to a faster core or clock (the stub work drops from 5.4 to 0.8 µs). But its
wake-from-idle latency doubles (mach_sem request-to-woken p50 12.9 → 24.3 µs, p99 27 → 57 µs), and
`interval_start` adds about 5.7 µs on the measured path.

These did not recover it:
- tighter deadlines (20, 50 µs);
- starting the interval off the measured path;
- raising the time-constraint `computation` to 2 ms (PR #91 review).

The first version of this write-up (for #90) quoted nowi numbers as join-only, because the bench had
no join mode yet. The real `join` mode was added in #74. In the PR #91 review's isolated h128 runs,
join p99 was 74–88 µs for os_sync and 56–65 µs for mach_sem. In this baseline the medians are 80 µs
(os_sync) and 48 µs (mach_sem), close to nowi idle. For os_sync, join is below wi on every run. For
mach_sem and spin the per-run ranges overlap (spin join 49–82 against wi 61–147), so join is lower on
the median, not on every run.

## Recommendation

**Decided (#90, option B; ADR 0028): join the work interval, no per-wake start/finish; os_sync
stays the mechanism (ADR 0021), and mach_sem is the fallback.** At h128 with `join`, os_sync's p99 is
79.6 µs [64–82], mach_sem's 48.2 [45–53] and spin's 58.6 [49–82]. All three pass the 100 µs target on
every run, so ADR 0021's os_sync choice stands under ADR 0028. mach_sem has about 30 µs more margin and is the
fallback if M1 measurements with real scsynth load straddle the target. The bridge has wide margin
against xruns: the worst p99 measured (162 µs, os_sync h512 wi) is about 4% of its 3.7 ms budget.

The other options in #90 were not taken:
- **A.** Keep start/finish per wake and change the target.
- **C.** Pipelined by default.
- **D.** mach_sem with start/finish.

**M1 follow-ups, measured alongside B:**
- **E, a predictive pre-wake spin.** The engine wakes itself about 30–50 µs before the expected
  request (it knows the host period) and spins until the request arrives. This takes wake-from-idle
  off the critical path, at a small CPU cost per block.
- Bracket only real DSP work with the interval, once scsynth runs.
- Load from real-time threads, not default-priority ones.

## Option E, the predictive pre-wake spin, against B (M1, ticket #130)

Measured 2026-12-20 on the same machine (Apple M1 Pro, macOS 27.2.1, Debug build) at commit 3f6ddf4,
with the ticket's done-when, run once under `caffeinate -i`:
`just test bridge && just bench bridge --target bench/targets/bridge-m1.json`. 1-minute load average
1.62 at the start and 2.97 at the end (other sessions open), so these are not quiet-machine numbers.
7 runs; each value is the median, with [min–max] over the runs. The verdict and the first table are
the output of `bench/suites/bridge/verdict.py bench/results/3f6ddf4-apple-m1-pro.10c.macos-27.2.1.json`.

**E as built** (`wait_prewake` in `engine/bridge/wake.h`, `--mechanism prewake` in `bench/bridge/`):
the engine predicts the next request as its last request time plus its wake period, sleeps in the
B mechanism's timed wait (the os_sync deadline wait, flagged so the host's notify still wakes it)
until predicted − L, spins on the request word for at most S = 200 µs, then blocks again. L ∈ {25,
50, 100} µs; host blocks 32, 64, 128 and 512; join only; h128 also under the bench's `--load`.
B is ADR 0028's join-only configuration with os_sync, mach_sem and spin.

**BRIDGE E-vs-B: B (h128 join load: E best L=50 vs B best spin: p99 38.7 vs 19.2 us, 102% higher, needs >= 20% lower)**

The criterion (ticket #130): E wins only if, at h128 + join under load, its best L gives a p99 at
least 20% below B's best mechanism, its spin CPU per block is at most 5% of the block period, and it
adds no xruns. E met the CPU and xrun conditions but not the latency one, so B stays and no ADR is added.

| h128 join load | p99 µs, median [min–max] | spin % of block | xruns/10k, sum of runs |
|---|---|---|---|
| B os_sync | 34.8 [32–45] | - | 0 |
| B mach_sem | 29.7 [27–36] | - | 0 |
| B spin | 19.2 [18–22] | - | 0 |
| E L=25 | 41.6 [33–50] | 0.008 | 0 |
| E L=50 | 38.7 [32–45] | 0.057 | 0 |
| E L=100 | 46.5 [35–50] | 0.195 | 0 |

Idle at h128 (join), p99 µs: os_sync 63.9 [58–77], mach_sem 54.0 [45–58], spin 49.5 [43–62]; E L=25
70.9 [58–78], L=50 68.8 [60–82], L=100 62.2 [57–86]. All five targets in `bridge-m1.json` pass,
including `bridge.wake.prewake.h128.join.p99_us` (61.4, the best L in each run) and
`bridge.xruns_per_10k.prewake.h128.join.load` (0, the worst L in each run). 0 xruns in all
30 scenarios (33,000 wakes). Across host blocks E tracks os_sync, its fallback mechanism: h32 69.0, h64 68.9 and h512 113.3 µs
(best L) against os_sync 67.6, 67.2 and 126.5.

**Why E does not help: the pre-wake almost never happens before the request.** Per answered request,
the bench counts which phase saw it (`early_pct`: the timed wait was still asleep; `hit_pct`: the spin
caught it; `engine_fallback_pct`: it blocked after the spin). At h128 under load: early 99.4 / 93.6 /
93.4%, hit 0.5 / 6.3 / 6.5%, fallback 0 / 0 / 0% for L = 25 / 50 / 100. Idle, early is 98.5–98.7% at
every L. So in more than 93% of wakes E is the plain os_sync wake, plus a spin that rarely runs.
The prediction itself is good: a temporary instrumented run (h128, L = 100, 500 blocks) found the
request within −18 / +14 µs (p1 / p99) of the predicted time. The timed wait is the problem. The os_sync
deadline wait carries timer leeway of about a quarter of its timeout. On a time-constraint thread
with nobody waking it, a 2.5 ms wait (about the pre-wake sleep at h128) returned 635 µs late at p50
(500 waits; 100 µs: 27 µs; 500 µs: 131 µs; 10 ms: 2.0 ms). `mach_wait_until` was 11 µs late at p50 over the same
2.5 ms. That was a side check with a throwaway program, not a repo command. The bench's own
`prewake_late_us` (how late the spin began past predicted − L, over the few waits whose timer did fire
before the request) is 29–110 µs. It is biased low, because it leaves out the waits where the timer was
later than the request.

**What this leaves open.** E as specified is ruled out by the timer, not by the idea. A pre-wake on a
timer without leeway (for example `mach_wait_until` to predicted − L, then the spin) is a different
design: until predicted − L it cannot be woken by a request that comes early. Whether to measure it is a
decision for a new ticket. B's numbers here also differ from the M0 table above. Under load, spin
(19.2 µs) beat mach_sem (29.7) and os_sync (34.8). Only `join` ran, and the ambient load was different.
