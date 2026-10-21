# Design study: spreading downloads over several connection threads

Status: **open** — this document states the problem and the options; nothing is
implemented yet. Today all HTTP traffic runs on one network thread (`fdl-net`).

## 1. The problem

The network thread runs `curl_multi_perform` for every request of every download, and
with it every write callback (`onData`), every request completion (`onDone`), the
per-download housekeeping (`tick`: speed meters, connection controller, `fill`, sidecars,
events) and the commands from other threads. That is simple and lock-free, but:

1. **One core is the ceiling.** Receiving data costs CPU: TLS decryption (AES-GCM, roughly
   1–3 GB/s per core with AES-NI), libcurl's buffer handling, and our copy into the disk
   queue. Measured on this machine (plain HTTP from localhost, `tests/bench/bench.py big`):
   512 MiB took 0.69 s of CPU, i.e. roughly 750 MB/s per core before TLS. Over HTTPS, and
   with several fast downloads, one thread saturates somewhere in the multi-gigabit range.
2. **Everything shares one timeline.** A slow step for one download delays all of them:
   a big `describe()` for a long HLS playlist, an event callback that takes long, a
   synchronous file-system call during `prepare`, many `curl_easy_pause` toggles under a
   speed limit.
3. **Head-of-line effects on wake-ups.** One `curl_multi_poll` covers all sockets; a busy
   download's sockets keep the loop spinning for everyone.

For a typical home connection (≤1 Gbit/s) a single thread is plenty; the question is how
to scale beyond it without losing the property that makes the engine simple.

## 2. What the current design relies on

| Invariant | Where | What breaks with several threads |
|-----------|-------|----------------------------------|
| A `Task` and its transfer are touched by one thread only | everything in `Engine.cpp`, the transfers | concurrent `onData` for the same task would race on `segs_`, `downloaded`, HLS `size_`/`appended_` |
| One libcurl multi handle, used by one thread | `RequestPool` | a multi handle must not be used from two threads; an easy handle can only be in one multi at a time (it can move between multis only while not transferring) |
| The connection cache lives in the multi handle | libcurl | a request started on another thread's multi can't reuse this thread's open connection (TCP+TLS setup again) |
| `Limiter` is a plain token bucket | `Limiter` | tokens taken from several threads need atomics or a lock |
| `Scheduler` counts active downloads across all tasks | `Scheduler` | needs a global view (one place decides) |
| Per-download controller samples its own throughput | `Task::updateControl` | needs the sum over threads if a download is spread |
| `TaskEvents::deliver` posts to "the" network thread | `TaskEvents` | needs to post to the thread that owns the task |
| Disk lanes are per download | `IoQueue` | already thread-safe; unaffected |
| `Reporter` | `Reporter` | already locked; unaffected |

## 3. Options

### A. Pin each download to one of N connection threads

Each thread has its own `RequestPool` (multi handle), command queue and set of tasks; a new
download goes to the least-loaded thread and stays there.

- **Synchronization:** none on download state. Shared services become thread-safe: the
  limiter (an atomic token bucket — `fetch_sub` on tokens, refill by whichever thread
  notices the time passed, or a small mutex), the scheduler (decide centrally, then post the
  start to the owning thread), `deliver` routes by owner.
- **Pros:** keeps the single-owner model per download; scales with the number of
  downloads; connection reuse stays within the thread that talks to that host (if downloads
  to the same host are pinned to the same thread).
- **Cons:** one very fast download still uses one core; load imbalance if one thread gets
  the heavy downloads (re-pinning at download start helps; moving a running download means
  moving its easy handles between multis between requests).

### B. Spread one download's requests over several threads

The task is shared; each thread runs some of its requests.

- **Synchronization needed:**
  - segment table: concurrent writers advance different segments, but splitting changes a
    segment's `end` while its writer may be writing near it. With atomics: `end` as
    `std::atomic<int64_t>`, writers clip with an acquire load; the splitter only splits at
    `offset + margin` (so a write in flight can't cross it) and publishes the new end with
    a release store; the new segment is appended to storage that never reallocates (a
    fixed-capacity array or `std::deque`), its index published atomically.
  - `downloaded` per segment: `std::atomic<int64_t>` (relaxed is enough for progress; the
    sidecar needs a consistent snapshot → copy under a seqlock or take a short lock).
  - retries / `retryAt` per slot, `ctlErrors`: atomics or owned by the thread running that
    slot.
  - HLS: `store()` decides "append now or park" from `appended_` — a race between two
    fragments finishing at once; needs a lock (cheap: once per fragment, not per chunk) or
    a single "assembler" thread fed by a queue.
  - the controller: sum throughput over threads (per-thread counters, summed by one owner).
- **Pros:** a single download can use several cores.
- **Cons:** the hot path (`onData`) gets atomics and careful memory ordering; bugs here are
  data-corruption bugs (overlapping writes, double-appended fragments); connection reuse is
  per thread, so more TCP+TLS setups.

### C. Keep one network thread, move work off it

Leave HTTP on one thread but take everything else away from it: describe/events on a
reporter thread fed with snapshots, all file-system calls on the disk lanes (prepare's
`create_directories`, `fallocate`, sidecar loading), TLS stays where libcurl does it.

- **Pros:** small change; removes the "everything shares one timeline" problem (2) and part
  of (3).
- **Cons:** doesn't lift the one-core ceiling (1).

### D. libcurl-level options

- `CURLSH` share handles can share the **DNS cache** and **TLS session cache** between
  threads (with lock callbacks), which reduces the cost of A and B (no repeated DNS lookups,
  resumed TLS handshakes). Sharing the **connection cache** across multi handles is not
  supported the same way, so open connections stay per thread.
- HTTP/2 multiplexing (ROADMAP P7) changes the picture: many requests on one connection
  belong to one multi handle, which favours A.

## 4. What to measure before deciding

1. CPU per GB on one thread **over HTTPS** (a local TLS server: e.g. nginx or
   `openssl s_server -WWW`; Python's server is too slow to measure against).
2. How busy the network thread is during real downloads: share of time in `perform`,
   `tick`, `emit`; distribution of loop-iteration times (`perf`, now that threads are
   named: `perf report --sort comm`).
3. With the limiter on: pause/unpause rate and its CPU.
4. For B: how often splits happen and how long writes run near a segment end (to size the
   split margin).

## 5. Suggested order

1. Option C (cheap, useful anyway), and make the shared services thread-safe (atomic
   limiter, central scheduler, `deliver` routed by owner).
2. Option A with N = min(cores, 4) connection threads, plus `CURLSH` for DNS/TLS sessions.
3. Measure (section 4). Only if single downloads need more than one core: Option B for
   `SegmentedTransfer` first (its writes go to independent offsets; HLS needs the assembler).
