# Day 11 · Web crawler

**Phase:** Warm-up

**Number to memorize:** 1B pages a month ÷ 2.5 × 10⁶ s ≈ **400 pages/s**; at ~100 KB a page that's ~40 MB/s and ~100 TB a month.

## Model solution

### Requirements
- **Functional:** start from seed URLs, fetch pages, extract links, store raw HTML for a downstream indexer, recrawl pages so content stays fresh.
- **Non-functional:** ~1B pages a month; polite (respect robots.txt, at most ~1 request per host per second); robust to bad HTML, slow servers and crawler traps; no duplicate URLs or content; scales horizontally.
- **Out of scope:** indexing and ranking, JavaScript rendering, images and video.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Average fetch rate | 1B pages ÷ (30 × 86,400 s ≈ 2.5 × 10⁶ s) | **~400 pages/s** |
| Peak | × 2–3 | ~1K pages/s |
| Raw storage | 1B × 100 KB | 100 TB a month |
| 5 years | 100 TB × 12 × 5 | 6 PB raw, ~1.5 PB compressed |
| Bandwidth | 400/s × 100 KB | 40 MB/s ≈ 320 Mbps |
| Seen-URL Bloom filter | 10B URLs × ~10 bits (1% false positives) | ~12 GB, fits in RAM |
| Frontier | 10B URLs × ~100 B | ~1 TB, disk-backed |

### API
Mostly internal. A small admin API: `POST /seeds {urls[]}`, `GET /status` (pages/s, frontier size, errors), `PUT /domains/{host}/rate`.

### Data model
- **Seen-URL store / metadata DB** (Cassandra or another KV store), primary key `url_hash` = hash of the normalized URL. Columns: `url`, `last_crawled_at`, `status`, `content_checksum`, `next_crawl_at`.
- **Raw pages** in S3, keyed by `url_hash/crawl_time`.
- **Frontier** in a disk-backed queue (Kafka or a custom queue), partitioned by `hash(host)` so each host lives on exactly one worker.

### High-level design

```mermaid
flowchart LR
  S[Seed URLs] --> FQ
  subgraph Frontier[URL frontier]
    FQ[Front queues<br/>by priority] --> RT[Router<br/>host → back queue]
    RT --> BQ[Back queues<br/>one per host]
  end
  BQ -->|next URL, politeness delay| F[Fetcher workers]
  F <-->|cached lookups| DNS[(DNS cache)]
  F <-->|robots.txt, TTL| RB[(Robots cache)]
  F -->|raw HTML| OS[(Object store<br/>S3)]
  F -->|fetched page| PQ[[Parse queue]]
  PQ --> P[Parser + link extractor]
  P -->|checksum / simhash| CD{Content seen?}
  CD -->|new| META[(Metadata DB<br/>PK = url_hash)]
  P -->|normalized links| UF[URL filter<br/>depth, traps, domains]
  UF --> BF{Bloom filter<br/>URL seen?}
  BF -->|maybe| KV[(Seen-URL store<br/>PK = url_hash)]
  BF -->|new| FQ
  KV -->|not seen| FQ
```

**Crawl loop**
1. URLs enter front queues by priority (page importance, how often it changes).
2. A router moves them to per-host back queues. A worker takes the next host whose politeness delay has passed.
3. The fetcher resolves DNS from a local cache, checks the cached robots.txt, and fetches with a timeout and retries with backoff.
4. Raw HTML goes to S3; the page goes on the parse queue.
5. The parser computes a checksum or simhash and drops duplicate content.
6. Links are normalized (lowercase host, strip fragments and tracking params, resolve relative paths), filtered for traps, then checked against the Bloom filter and seen-URL store. Only new URLs go back into the frontier.

### Key flow

```mermaid
sequenceDiagram
  participant BQ as Back queue (host)
  participant F as Fetcher
  participant R as Robots cache
  participant W as Website
  participant S as S3
  participant P as Parser
  participant B as Bloom filter + seen store
  participant FQ as Frontier
  BQ->>F: next URL (after per-host delay)
  F->>R: allowed by robots.txt?
  R-->>F: yes
  F->>W: GET page (timeout, retries with backoff)
  W-->>F: HTML
  F->>S: store raw page
  F->>P: enqueue page
  P->>P: extract + normalize links
  P->>B: seen hash(normalized URL)?
  B-->>P: new URLs only
  P->>FQ: enqueue new URLs with priority
```

### Deep dives
- **URL dedup.** Normalize, then hash. A Bloom filter (~12 GB) answers "definitely new" in memory; a "maybe seen" falls through to the seen-URL store keyed by `url_hash`. The key is the hash of the URL, not a generated ID, because the hot-path question is "have I seen this URL?"
- **Politeness.** One back queue per host plus a host → queue mapping table and a per-host next-allowed time (a min-heap). robots.txt is cached with a TTL (about a day). Crawl-delay overrides the default.
- **Content dedup.** Checksum for exact copies; simhash for near-duplicates (mirrors, session IDs in URLs).
- **Crawler traps.** Cap URL length and path depth, cap pages per host per crawl, and detect repeating path segments (calendar loops).
- **Freshness.** `next_crawl_at` based on how often a page has changed; news sites hourly, static pages monthly.
- **Scaling 10×.** Partition the frontier and seen-URL store by `hash(host)` and add workers. Each host maps to one partition, so politeness stays local and there's no cross-worker coordination. Replicating the queue doesn't add throughput; partitioning does.
- **Failures.** The frontier is durable (Kafka/disk), so a dead worker's partition is reassigned and resumes from its last offset. Slow hosts time out and back off without blocking other hosts.

### Scaling, failure and monitoring
- **Bottlenecks:** DNS (run a local caching resolver), politeness limits on big hosts, parser CPU.
- **Monitor:** pages/s, fetch error rate by status code and host, frontier size and age, duplicate rate, robots.txt denials, bytes stored per day.

## Points a strong answer also covers
- State 400 pages/s early and use it to size fetchers (~50 pages/s per async fetcher → ~10–20 fetchers with headroom).
- Recompute bandwidth and storage whenever a QPS number changes.
- Multiply storage by the retention period and compression ratio.
- Mention DNS caching as an early bottleneck.
- Say why the frontier is partitioned by host: politeness and locality.
