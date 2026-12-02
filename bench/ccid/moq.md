# MoQ (`moq-rs`) arm for the CCID benchmark (#40, #143)

The matrix includes a `moq` arm so a Media-over-QUIC relay can sit in
the same cells as the GMTP CCIDs and the TCP references. Issue #40 is
the go / no-go baseline for MoQ; this harness does **not** close it.

## Status on this box (2 December 2026, America/Maceio)

`moq-rs` is not installed, not pinned, and not on `PATH`. The arm is
therefore an **optional stub**: `run.py` records a skip
(`skip_reason` points here) and does not fail the run. No MoQ
goodput, stall or Jain number is claimed.

## What a go would look like

1. Pin a `moq-rs` revision (publisher, relay, subscriber) in this
   file and build it on **local disk only** (for example
   `out/moq-rs/`, gitignored). No AWS, no paid runners.
2. Teach `run.py` to start the relay in the east namespace and the
   publisher in the west namespace, through the same `gmtp-impair`
   bottleneck and the same seeds as the GMTP arms.
3. Emit `gmtp-ccid-bench-v1` JSON (stalls at 200 ms and 1 s, latency
   percentiles, startup, goodput) so `analyze.py` can load it.
4. File the build-and-smoke report on #40 (go or no-go, pinned
   revision, wall-clock). Until then MoQ stays in the related-work
   and claims matrix only (#21, #40, #44).

## Detection

`run.py` looks for `moq-relay`, `moq_relay` or `moq-pub` on `PATH`.
When one of those binaries appears, a later change can flip the arm
from stub to runnable without touching the matrix ids.
