# Platforms that throttle downloads — analysis and plan (26 November 2026)

First, what "throttling" means, because the right answer depends on *what* is being limited.
fdl already handles some of these; this lists which, what is missing, and what I'd try next,
each with a way to measure it (so we don't ship guesses).

## 1. The kinds of limit, and what beats each

| # | The server limits… | Symptom | What helps | In fdl now |
|---|---|---|---|---|
| 1 | **speed per connection** (seen on some streaming CDNs: 0.1–0.3 MB/s each) | each connection is slow but ten are ten times faster | more parallel connections; for HLS, more fragments in flight; **splitting the unfinished fragments** so the last ones don't use one connection each | adaptive window with an upward probing ceiling (`ConnectionController`); **fragment splitting (any number of pieces), done** |
| 2 | **speed per request / per chunk** (YouTube-style: fast at first, then slow within one request) | speed decays *within* one request | drop the decayed connection and continue on a fresh one (same effect as asking for small ranges) | **done** (section 2); `maxRequestSize` still exists for explicit chunking |
| 3 | **a burst, then a cap** (token bucket per connection) | very fast first seconds, then a flat low rate on that connection | a *fresh* connection gets a new burst: replace connections after they decay | **done**, HLS and plain files (section 2) |
| 4 | **speed per client/IP in total** | adding connections adds nothing | nothing to gain; stay polite, don't thrash | plateau detection backs off (non-HLS); HLS only on push-back; **no extra reconnecting on a flat link** (tested) |
| 5 | **number of connections per client** | `429`/`503` when more than N | learn N, stay under it | back-off on push-back (and **splitting pauses for 30 s** after one); the limit is forgotten when the download ends |
| 6 | **by HTTP/2 multiplexing** (your N "connections" are N streams on one TCP connection that is itself throttled) | more connections, no more speed | one TCP connection per request | **already so**: `CURLMOPT_PIPELINING = NOTHING` in `RequestPool` (I wrongly listed this as missing in the first draft) |
| 7 | **by time of day / reputation** | slows down over hours | schedule, lower concurrency; nothing technical beats it | scheduling not built |
| 8 | **by token** (temporary URLs that expire, or slow down when stale) | speed drops after a pause, or `403` | refetch the URL | done for media jobs; HLS "dead URL" handling |

Types 1–3 are the ones where a download manager can do much better than a browser. 4 and 7
are limits you respect rather than beat. 5 is mostly about not making things worse.

## 2. What was built (26 November 2026)

**Fragment pieces (HLS, `HlsSplit.cpp`).** When connections are idle and every fragment has been
started, the unfinished part of the fragment with the most time left (bytes left ÷ that
connection's speed, at least 1.5 s and 256 KiB) is cut in two: the second half is asked for by a
helper with a Range header while the original stops where the helper starts; repeatedly, so every
free connection gets work. The pieces are joined in memory, before decrypting. A server that
ignores `Range` is noticed (a 200 for a ranged request) and splitting stops for that download; a
failing piece sends its fragment back to be fetched whole; a 429/503 pauses splitting for 30 s.

**Replacing slow connections (`SlowWatch`, HLS and plain files).** Every request's speed is
sampled twice a second. A connection is "slow" when, for two samples in a row, it runs below 35 %
of what this download's *fresh* connections start at (a fading peak) or of the middle of the running
ones, **and** replacing it would save at least 1.2 s (bytes left × the speed difference − 0.3 s for
a new connection). Then it is dropped and its work continues on a brand-new connection
(`CURLOPT_FRESH_CONNECT`): for a fragment, a helper takes everything it has not received yet; for a
file, the segment's next request starts at the byte where it stopped. At most one replacement per
quarter second, two per fragment. The list shows "The server slows its connections down: fdl keeps
replacing the slow ones" once it has happened three times, so you can tell what is going on.

**Measured**, on local servers that throttle per connection (`tests/support/server.py` got a
`--burst` mode: each connection's first N bytes are fast, then `--rate`). Output bytes are
identical in every case.

| Scenario | Before | After |
|---|---|---|
| HLS, 12 × 4 MiB, 1 MiB/s per connection, 8 connections | 8.0 s | **6.0 s** (ideal 6) |
| HLS `tail-hls` benchmark, 12 × 8 MiB | 16.1 s | **13.1 s** (ideal 12) |
| HLS with AES-128 | 3.0 s | **2.3 s** |
| HLS, 16 × 2 MiB, 4 connections, fast first MiB then 256 KiB/s | 28.0 s | **16.0 s** (−43 %) |
| plain file 24 MiB, 4 connections, fast first 2 MiB then 256 KiB/s | 16.0 s | **6.1 s** (−62 %) |
| HLS, flat 512 KiB/s per connection (nothing to gain) | 12.0 s | 12.0 s |
| plain file, flat 512 KiB/s | 6.0 s | 6.0 s |

The last two rows are the guard: on a link where every connection is equally capped, nothing is
flagged and nothing reconnects (`tests/integration/throttle.py`, `hls_split.py`, and a unit test of
`SlowWatch`, all part of `ctest`). Also with a server without Range support and with one answering
every 4th request with 503. Cost: peak memory +7 MiB on the AES benchmark (pieces are joined by
copying); the other benchmarks are unchanged.

What it cannot do: a limit on the whole IP or account (types 4, 7), or a server that is slow for
every connection equally. Those need patience, not cleverness.

## 3. What is left, in order of expected value

**A, B, D** (replace decaying connections, HTTP/2 counting, automatic request sizes) are covered by
section 2 and by the existing one-request-per-TCP-connection setting.

**C. Remember what each host tolerates (type 5) — not done.** Store per host: the highest connection count
that did not draw a 429/503, the speed per connection, whether Range works, whether h2 helps. Next
time start there instead of probing. `Habits` already stores per-site choices, so this is an
extension of an existing store. Value: faster starts, fewer errors.

**E. Be a good citizen (types 4, 7) — not done.** When total throughput stops growing with more
connections, *reduce* concurrency instead of holding the maximum (HLS currently only backs off on
push-back). Add scheduling and "limit speed during these hours" for the case where being polite
avoids a ban.

## 4. Things I would not do

* **Pretend to be someone else** to dodge a limit (rotating IPs or identities, spoofing a
  premium account, defeating a site's access control). That moves from "ask efficiently" to
  circumventing a restriction the site chose, it gets users banned, and it is the kind of thing
  that gets an extension removed from the stores. Everything above only changes *how we ask*
  (ranges, connection reuse, request sizes, concurrency) using the user's own session.
* **Hammer a server that says no.** The 429/503 back-off stays mandatory and wins over every
  optimisation.

## 5. How we would know it works

Each item gets a test-server mode and a number, like the HLS ones: `--burst` for A/D,
an h2 server with a per-connection cap for B, `--max-conns N` (answers 429 beyond N) for C. Real
hosts only confirm; the regression tests must pass offline. If you can name the platforms you
have in mind (and whether their throttle looks like "slow from the start", "fast then slow" or
"slow after a while"), I can say which of A–E applies and add a faithful test mode for it first.
