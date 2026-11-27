# Rubrik HLD · Highest-occurring word across GitHub repositories

**Reported:** Software Engineer, India, 2.5 years' experience, April 2026 (the same loop as the System Coding rounds you're preparing for).

**Number to memorize:** **1 PB per day ≈ 12 GB/s**, because 10¹⁵ B ÷ 86,400 s ≈ 1.2 × 10¹⁰ B/s.

## Model solution

### Clarifying questions (Rubrik grades this part on its own)
Ask these before drawing anything, then state the assumptions you'll use:

| Question | Assumption for this answer |
|---|---|
| All repos or public only? Which branch? | Public repos, default branch, latest commit only |
| What is a "word"? Code identifiers, comments, README prose? | Split on non-alphanumeric characters, lowercase, length 2–40; count code and text alike |
| Forks and copies of the same file: count once or many times? | **Count each unique file content once** (dedupe by git blob SHA) |
| Skip binaries, vendored code, generated files? | Yes: skip by extension, size > 1 MB, and paths like `vendor/`, `node_modules/` |
| Just the top word, or top K? Exact or approximate? | Top K = 100, exact counts |
| One-off job or kept up to date? | Full run once, then a daily incremental update |

### Requirements
- **Functional:** compute the top K words and their counts across all repos; answer `top-words?k=` queries; refresh daily.
- **Non-functional:** the full run finishes within about a day; the job survives worker crashes without double counting; respects GitHub's rate limits; reads are cheap because the answer is precomputed.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Repos | assume ~500M public; dedupe forks and copies by content | ~200M repos' worth of unique files |
| Text per repo after filtering | assume ~5 MB at HEAD | |
| Total input | 2 × 10⁸ repos × 5 × 10⁶ B = 10¹⁵ B | **~1 PB** |
| Throughput for a 1-day run | 1 PB ÷ 86,400 s | **~12 GB/s** |
| Workers | 12 GB/s ÷ ~100 MB/s per worker (download + tokenize), × 2 headroom | **~250 workers** |
| Words read | 1 PB ÷ ~6 bytes per word | ~2 × 10¹⁴ words |
| Distinct words | identifiers explode the vocabulary: assume ~10¹⁰ | |
| Count table | 10¹⁰ × ~30 B (word + 8-byte count) | **~300 GB**: too big for one machine, fine split across reducers |
| Reducers | 300 GB ÷ ~30 GB each in memory | **R ≈ 10–20** |

### API
- `GET /top-words?k=100` → `[{word, count}]`, served from a precomputed result.
- `GET /words/{word}` → its count (a lookup in the result table).
- Internal: `POST /jobs` starts a run; `GET /jobs/{id}` shows progress.

### High-level design

![Architecture](architecture.png)

*Source: [architecture.mermaid](architecture.mermaid)*

**How a run flows**
1. The **coordinator** lists repositories and splits them into tasks of a few hundred repos each, pushed to a task queue. A checkpoint table records which tasks are done.
2. Each **map worker** takes a task, shallow-clones the default branch (or reads an archive), and skips files it shouldn't count. For every remaining file it checks the **seen-blob set**: a file whose blob SHA was already counted is skipped, which dedupes forks and copied files for free.
3. The worker tokenizes and counts words into a **local hash map** (a combiner). Instead of emitting "the: 1" ten million times, it emits "the: 10,000,000" once.
4. It writes its partial counts split into R files, one per partition, where `partition = hash(word) mod R`. Every occurrence of a word, from every worker, lands in the same partition.
5. Each **reducer** reads its partition from all tasks, sums counts per word, and keeps a **min-heap of its top K**.
6. A **final merge** takes the R top-K lists and keeps the overall top K. The full word-count table and the top K go to a result store behind the query API.

### Deep dives
- **Why partition by word.** Because each word lives in exactly one reducer, that reducer's count for the word is final, so merging the R local top-K lists gives the exact global top K. The common mistake is to take a top K per *mapper* and merge those: a word that's 101st everywhere but appears everywhere can be the true winner and get dropped.
- **Hot words.** "the", "return", "i" appear billions of times. Without the combiner, one reducer would receive billions of records for them. With it, each reducer gets at most one record per task per word.
- **Exactly-once counting on retries.** Tasks are retried when a worker dies. Each task writes its output files under its own task ID, and the coordinator marks a task done only after all R files are written. Reducers read only outputs of tasks marked done, once each, so a retried task never counts twice.
- **Dedup by content (the Rubrik angle).** A git blob SHA is a hash of the file's content, exactly like the content addressing Rubrik uses to dedupe backups. Thousands of forks share most blobs, so this cuts the input several times over.
- **Daily incremental update.** Read the day's push events. For each changed file, *add* the counts of the new blob and *subtract* the counts of the old one. Old blobs are immutable, so their counts can be recomputed on demand. Re-run the reduce only for affected words and re-merge the top K.
- **Approximate alternative.** If exact counts aren't required, each worker keeps a Count-Min Sketch plus a small heap of heavy hitters (Misra–Gries). Sketches merge by addition, memory is megabytes instead of 300 GB, and the error is bounded. Offer this as the trade-off, not the main answer.
- **Getting the data.** Cloning hundreds of millions of repos is the real bottleneck. Respect rate limits with a per-host token bucket in the workers, prefer bulk sources (archives or public datasets) when allowed, and keep shallow clones on local disk only while a task runs.

### Variant: unreliable workers, no managed services
One version of the question adds: *"the workers are unreliable machines, and you can't use managed services"* (no cloud queue, no object store, no Spark). What changes:
- **The coordinator becomes yours to build.** It keeps a task table (task → pending / leased / done) and writes every change to a log file on disk, so a restarted coordinator rebuilds its state by replaying the log. For availability, run a standby that receives the same log.
- **Leases and heartbeats instead of a queue.** A worker *leases* a task for, say, 2 minutes and sends heartbeats. If the lease expires without a heartbeat, the coordinator gives the task to another worker.
- **Stragglers.** Near the end of a phase, start a second copy of the slowest tasks on idle machines (speculative execution) and take whichever finishes first.
- **Shuffle without an object store.** Each mapper writes its R partition files to its own local disk. Reducers fetch them over the network. If a mapper's machine dies before its files are fetched, the coordinator re-runs that map task elsewhere. For durability, a mapper can also copy its files to one other machine.
- **Exactly-once still holds.** Outputs are named by task and attempt. The coordinator records which attempt of each task succeeded, and reducers read only that attempt, so duplicates from retries and speculative copies are ignored.
- **Partial failure of a reducer.** It simply reruns: its inputs are still on the mappers' disks (or their copies).

### Scaling, failure and monitoring
- **10× more data:** add map workers (throughput) and raise R (memory per reducer). Nothing else changes.
- **Failures:** a dead worker's task times out and goes back on the queue; a dead reducer reruns from the shuffle files, which are durable in object storage.
- **Monitor:** tasks done vs total, bytes per second, skipped-blob ratio (how much dedup saves), reducer memory, rate-limit rejections, stragglers (tasks taking 10× the median).

## Points a strong answer also covers
- Spend the first five minutes on clarifying questions; "what is a word?" changes the whole answer.
- Say "map, combine, shuffle by word, reduce, merge top K" out loud before drawing.
- Show the arithmetic from 1 PB to 12 GB/s to ~250 workers.
- Explain why per-reducer top K is exact but per-mapper top K is wrong.
