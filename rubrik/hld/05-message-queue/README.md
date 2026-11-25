# Rubrik HLD · Publish–subscribe message queue

**Reported:** fresher question list: "Design a messaging queue system supporting publishers and subscribers, covering the high-level architecture and the API surface publishers and subscribers would use." Listed discussion points: durable per-topic logs, independent subscriber offsets, horizontal partitioning, at-least-once vs exactly-once delivery, and subscribers that fall behind after messages are purged.

**Number to memorize:** **one partition ≈ 10 MB/s**, and **storage = rate × retention × replicas.**

## Model solution

### Clarifying questions
| Question | Assumption for this answer |
|---|---|
| Queue (each message to one consumer) or pub-sub (each subscriber group gets every message)? | Pub-sub with consumer groups: every group gets every message, and within a group each message goes to one consumer |
| Ordering? | Per key (e.g. per order ID), not global |
| Delivery guarantee? | At-least-once by default; exactly-once as a follow-up |
| Can subscribers replay old messages? | Yes, within the retention period |
| Scale? | 1M messages/s, 1 KB each, 7-day retention |

### Requirements
- **Functional:** create topics; publish; subscribe as part of a consumer group; read from an offset; replay; retention-based deletion.
- **Non-functional:** durable once acknowledged (no loss if a broker dies); ordered per key; high throughput; slow consumers don't affect fast ones or publishers.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Ingest | 1M msg/s × 1 KB | **1 GB/s** |
| Retained data | 1 GB/s × 604,800 s (7 days) | ~600 TB |
| With 3 replicas | × 3 | **~1.8 PB** of disk |
| Partitions | 1 GB/s ÷ 10 MB/s per partition, × 3 headroom | **~300** |
| Disk writes incl. replication | 1 GB/s × 3 | 3 GB/s |
| Brokers | 3 GB/s ÷ ~300 MB/s per broker, then × 1.5 headroom | **~15 brokers** |
| Disk per broker | 1.8 PB ÷ 15 | ~120 TB each: many disks per broker, or tiered storage to S3 |

### API
**Publisher**
- `publish(topic, key, value, acks = all) → offset`. Same key → same partition → ordered.

**Subscriber**
- `subscribe(topic, group_id)` → the group coordinator assigns partitions to this consumer.
- `poll(max_messages, timeout) → [(partition, offset, key, value)]`
- `commit(partition, offset)`: "I've processed everything before this offset."
- `seek(partition, offset | earliest | latest)` to replay or skip.

**Admin**
- `create_topic(name, partitions, replication_factor, retention)`

### High-level design

![Architecture](architecture.png)

*Source: [architecture.mermaid](architecture.mermaid)*

**How it works**
1. A topic is split into **partitions**. Each partition is an **append-only log** on disk, split into segment files, and every message gets an increasing **offset**.
2. The producer library picks the partition from the key's hash, so one key always goes to one partition and stays in order. It batches messages for throughput.
3. Each partition has a **leader** broker and follower replicas on other brokers. Producers write to the leader; followers copy from it.
4. The **controller** (a small Raft group) stores which broker leads each partition and which replicas are in sync, and picks a new leader when a broker dies.
5. Consumers **pull** from an offset. A consumer group splits a topic's partitions among its members; separate groups read independently, each with its own committed offsets.

### Key flow

![Flow](flow.png)

*Source: [flow.mermaid](flow.mermaid)*

### Deep dives
- **Why an append-only log is fast.** Sequential disk writes and reads are fast; the OS page cache serves recent data from memory; and data goes from page cache to socket without copying through the application (`sendfile`). Consumers never delete messages, so many groups can read the same data.
- **Durability.** With `acks=all`, the leader acknowledges only after every in-sync replica has the message. Lose the leader and a follower that has every acknowledged message takes over.
- **Delivery semantics.**
  - *At-most-once:* commit the offset before processing. A crash loses messages.
  - *At-least-once (default):* process, then commit. A crash re-delivers some messages, so consumers must be idempotent.
  - *Exactly-once:* idempotent producers (a producer ID plus sequence numbers, so the broker drops duplicate sends) and transactions that write outputs and the offset commit together.
- **Retention and slow subscribers.** Old segments are deleted after 7 days whatever consumers have read. A consumer that falls further behind than that asks for an offset that no longer exists and gets "offset out of range". Its reset policy decides what happens: jump to `earliest` (it lost data, so alert) or `latest` (it skips data). Prevent this with consumer-lag alerts well before the retention limit.
- **Rebalancing.** When a consumer joins or leaves a group, its partitions are reassigned. Messages processed but not yet committed get re-delivered, which at-least-once already allows for.
- **Ordering vs parallelism.** One partition is consumed by at most one consumer in a group, so parallelism is capped by partition count. More partitions mean more parallel consumers, but more files and slower leader elections.

### Scaling, failure and monitoring
- **10×:** add partitions and brokers; move cold segments to object storage (tiered storage) so disk doesn't limit retention.
- **Failures:** broker dies → controller elects new leaders from in-sync replicas; consumer dies → rebalance; controller node dies → Raft elects another.
- **Monitor:** consumer lag per group (most important), under-replicated partitions, produce/fetch latency, disk usage vs retention, rebalance frequency.

## Points a strong answer also covers
- Separate "partition for scale and ordering" from "replica for durability" clearly.
- State where ordering holds (per partition, so per key) and where it doesn't (across partitions).
- Explain the three delivery guarantees by *when the offset is committed*.
- Answer the purge question with consumer lag alerts and an explicit reset policy.
