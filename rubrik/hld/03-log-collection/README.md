# Rubrik HLD · Scalable, fault-tolerant log and data collection

**Reported:** Software Engineer, 2.5 years' experience, 2025. "Design a scalable and fault-tolerant data collection system that can collect logs and data from various sources (e.g. application servers, tailing a file) and route them to different destinations (e.g. Elasticsearch, Kafka, S3)." The candidate said the round was vague and the interviewer barely contributed, so you have to drive it.

**Number to memorize:** **Kafka partitions = throughput ÷ ~10 MB/s per partition.** 2 GB/s ÷ 10 MB/s = 200.

## Model solution

### Clarifying questions
| Question | Assumption for this answer |
|---|---|
| How many sources, how much data? | ~10K hosts, ~1K lines/s each, ~200 bytes per line |
| Delivery guarantee? Can we lose logs? | At-least-once; no loss once the agent has the line; duplicates are handled downstream |
| Latency to Elasticsearch? | Searchable within ~10 s; S3 can lag by an hour |
| Who defines routing? Does it change often? | Teams write routing rules (source, level, service → sinks); changes apply without restarts |
| Transform data? | Parse, add fields (host, region), drop debug logs for some sinks |

### Requirements
- **Functional:** collect from SDKs, tailed files and syslog; route each event to one or more sinks by rules; let rules change at runtime.
- **Non-functional:** at-least-once delivery; a slow or down sink must not block the others or the sources; no data loss when a component restarts; scales horizontally.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Event rate | 10K hosts × 1K lines/s | **10M events/s** |
| Ingest bandwidth | 10M × 200 B | **2 GB/s** (16 Gbps) |
| Per day | 2 GB/s × 86,400 s | **~170 TB/day** raw |
| S3 per day | 170 TB ÷ ~10× compression | ~17 TB/day |
| Kafka partitions | 2 GB/s ÷ 10 MB/s | **~200** |
| Kafka retention, 3 days, 3 replicas | 170 TB × 3 × 3 | ~1.5 PB of broker disk |
| Collectors | 2 GB/s ÷ ~100 MB/s per node, × 2 headroom | **~40** |
| Agent disk buffer per host for a 1-hour outage | 1K × 200 B × 3,600 s | 720 MB per host: fine |

### API
- `POST /v1/events` (batch of events, gzip) → `202 Accepted` once durably written to Kafka.
- Agent config: sources to tail, batch size, buffer limit.
- `PUT /v1/routes/{id}` → `{match: {service, level}, sinks: [...], transform}`.

### High-level design

![Architecture](architecture.png)

*Source: [architecture.mermaid](architecture.mermaid)*

**How an event flows**
1. An **agent** on each host collects events: from apps through an SDK, from log files by tailing, and from syslog. It batches and compresses them, and buffers to local disk if it can't send.
2. It sends batches through a load balancer to **stateless collectors**, which authenticate, validate, add `source_id` and a unique `event_id`, and write to Kafka.
3. The collector answers `202` only after Kafka has durably stored the batch. Only then does the agent advance its checkpoint.
4. **Kafka** is the durable buffer between fast producers and slower sinks. The partition key is `source_id`, so events from one source stay in order.
5. **Router workers** parse and enrich events, apply routing rules from the config service, and write to per-sink topics.
6. **Each sink has its own consumer group** (Elasticsearch, S3, downstream Kafka), so a slow sink falls behind on its own without holding up the others. Events that keep failing go to a dead-letter queue.

### Deep dives
- **Tailing files safely.** Track each file by inode, not name, so log rotation (rename and recreate) doesn't lose or repeat lines. Save the read offset only after the collector acknowledges the batch. A crash then re-sends at most one batch, never skips one: that's at-least-once.
- **Duplicates.** At-least-once means some events arrive twice. Make sinks idempotent: Elasticsearch uses `event_id` as the document ID, so a duplicate overwrites itself. S3 files are written per partition and offset range, so a retried write replaces the same file.
- **Back-pressure.** If Kafka slows down, collectors push back with `429` or `503`, agents slow down and spill to disk, and once the disk buffer is full, agents drop the lowest-priority logs (debug first) and count what they dropped. Without this, one overload cascades to every host.
- **Sink isolation.** Elasticsearch going down for an hour just means its consumer group is an hour behind. S3 and Kafka keep flowing. Kafka's retention (3 days here) is the window to recover before data is lost.
- **Ordering.** Partitioning by `source_id` keeps one source's events in order; there's no global order, and nobody needs one.
- **Routing changes without restarts.** Workers watch the config service and swap in the new rule set atomically, behind a version number, so every event is routed by one complete version of the rules.
- **Multi-tenancy.** Per-team quotas at the collectors stop one noisy service from using all the capacity.

### Scaling, failure and monitoring
- **10×:** more collectors and router workers (stateless), more Kafka partitions and brokers, more sink consumers.
- **Failures:** collector dies → load balancer routes around it, the agent retries; router dies → its partitions move to other workers and continue from the last committed offset; sink down → its consumer lag grows, alert, catch up later.
- **Monitor:** agent buffer usage and drops, collector `429` rate, consumer lag per sink (the key metric), DLQ rate, end-to-end latency from log line to searchable.

## Points a strong answer also covers
- Use Kafka as the buffer between ingestion and delivery, and give each sink its own consumer group.
- Say exactly where the at-least-once guarantee comes from: checkpoint after acknowledgement.
- Explain how duplicates are made harmless (idempotent sinks), rather than promising exactly-once.
- When the interviewer is quiet, keep moving: state assumptions, then ask "should I go deeper on tailing or on sink isolation?"
