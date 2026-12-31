# Pixelfall implementation plan

## Qualify multiplayer on physical Wi-Fi

Use the same engine build and game scripts on each machine. Start the host
with `--direct --host PORT` and connect peers with `--direct --join IPv4 PORT`.
For replay, add `--record FILE` on the host. Record the build, seed, hardware,
OS, access point, band, signal and background traffic. Compare a wireless host
with a wired host serving wireless peers.

1. **Two machines.** Play for ten minutes in the default world. Both players
   dig, fill and erase around a pool crossing tile boundaries. Then run the
   [beam trace](pixelfall-architecture.md#beam-trace) for 30 minutes with
   `--beam-test` on both machines and `--ticks 108000` on the host. Compare
   the fracture, falling pieces and water release at matching view ticks. Replay
   both host recordings headlessly on each machine and verify every recorded
   tick.
1. **Five machines.** Run one host and four peers for 30 minutes in a shared
   area, then in five busy, separated areas. Use the
   [scripted regions traces](pixelfall-architecture.md#five-player-trace) as
   repeatable baselines. Exercise at least 100 split and reunion transitions,
   including overlapping activity, water crossing a seam and a return after a
   region freezes. Verify that matter, body ownership, edits and wakeups agree
   across the transitions. Check the final view tick on every peer. Record
   playable sessions for replay and compare streamed views with the host at the
   same tick.
1. **Impairment and recovery.** Use the
   [simulated Wi-Fi profiles](../tests/network.sh) as a baseline and
   measure the actual access point under load. Include a late join during a
   burn, a prolonged viewer stall and a short outage during a cut. Check that
   each numbered action takes effect once and the stalled viewer reaches a
   correct final view while other peers keep advancing. Report view holds, queue
   age and recovery time. Repeat the
   [replication benchmark](pixelfall-architecture.md#replication-benchmark)
   scenes during physical play, including the local and remote grabs. Check the
   rider against the deck through impact and ejection. Record corrections and
   frame times during heavy debris motion.

### Proposed targets for normal play

| Metric          | Initial target                                                                  |
| --------------- | ------------------------------------------------------------------------------- |
| World agreement | Zero mismatched recorded ticks, missing actions or duplicate actions.           |
| Host simulation | p99 ≤ 12 ms per tick, with no sustained backlog at 60 Hz.                       |
| View latency    | p99 ≤ 30 ms from the start of the view's host tick through client presentation. |
| Controls        | Immediate local preview and p95 ≤ 83 ms from input to confirmed visible effect. |
| Steady traffic  | Under 2 Mbit/s of aggregate host application downlink.                          |

Report p50, p95, p99 and maximum host tick time. Follow each transmitted view
through to presentation and match inputs to confirmations by action ID. Measure
prediction corrections, displayed-tick skew, view holds, queue age and traffic
bursts in shared and separated play. Report bulk transfers, socket bytes and
retransmissions separately from application downlink. Separate the 30 Hz quiet
cadence from 60 Hz motion, backpressure and missed presentation deadlines.
Use the same workload to evaluate fixes. Compare the
[host worker pool](pixelfall-architecture.md#host-worker-pool) with
`--workers 1` on the same host. Verify every recorded tick across worker
counts, including splits and reunions.

## Persist cold chunks on disk

After LAN qualification, extend the
[in-memory frozen chunk store](pixelfall-architecture.md#future-on-disk-world-saves)
so the host can commit cold chunks to disk, reclaim their memory and load them
on demand after a restart. Preserve edits, remaining material and prop timers,
prop masks and state, and the exact assets they reference. Install loaded chunks
at the normal tick boundary.

Verify a return after eviction and restart with edited terrain, paused timers
and props backed by anonymous assets whose runtime slots have been reused. Test
a chunk waking and changing during a write, and verify that the older write
cannot discard its newer edits. Report failed reads of saved chunks so the host
cannot silently regenerate over saved edits.
