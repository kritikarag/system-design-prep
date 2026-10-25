# Day 12 · Distributed key-value store

**Phase:** Warm-up

**Number to memorize:** Node count = **max(storage ÷ storage per node, QPS ÷ QPS per node)**. Size by both and take the larger.

## Model solution

### Requirements
- **Functional:** `get(key)`, `put(key, value)`, `delete(key)`. Keys up to ~256 B, values up to ~10 KB.
- **Non-functional:** p99 < 10 ms; 99.99% availability (~53 minutes of downtime a year); tunable consistency per request; scales horizontally to TBs and 100K+ ops/s; survives node and rack failures.
- **Out of scope:** range scans, secondary indexes, multi-key transactions.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Data | 1B keys × (100 B key + 1 KB value) | ~1.1 TB |
| With replication | × 3 | ~3.3 TB |
| Nodes by storage | 3.3 TB ÷ ~1 TB usable per node | ~4 |
| Traffic | 100K reads/s + 10K writes/s at peak | 110K ops/s |
| Nodes by QPS | 110K ÷ ~10K ops/s per node | ~11 |
| **Nodes** | max(4, 11), plus headroom | **~15** |

Key and value sizes add, they don't multiply: a row is key + value, not key × value.

### API
- `GET /kv/{key}?consistency=one|quorum|all` → `{value, version}` or 404
- `PUT /kv/{key} {value, version?}` → 200 / 409 on a version conflict
- `DELETE /kv/{key}` → writes a tombstone

### Data model
Each node stores `key → (value, version, timestamp, tombstone)` in an LSM tree: commit log → memtable → SSTables with per-file Bloom filters and background compaction. Partitioning uses a hash of the key on a consistent-hash ring.

### High-level design

```mermaid
flowchart LR
  C[Clients] -->|get / put| LB[Load balancer]
  LB --> CO[Coordinator<br/>any node]
  CO -->|hash key on ring| RING
  subgraph RING[Consistent-hash ring, virtual nodes]
    N1[(Node A)]
    N2[(Node B)]
    N3[(Node C)]
    N4[(Node D)]
  end
  CO -->|replicate to N=3, wait for W=2| N1
  CO --> N2
  CO --> N3
  N1 -.->|gossip: membership + failure detection| N2
  N2 -.-> N3
  N3 -.-> N4
  N4 -.->|hinted handoff when a replica is down| N1
  subgraph Engine[Storage engine on each node]
    WAL[Commit log] --> MT[Memtable] --> SST[SSTables + Bloom filters<br/>compaction]
  end
  N1 --- Engine
```

**Write path:** any node can coordinate. It hashes the key, finds the N=3 replicas clockwise on the ring, sends the write to all three and returns once W=2 acknowledge. Each replica appends to its commit log, then its memtable.

**Read path:** the coordinator asks R=2 replicas, returns the newest version, and repairs any stale replica in the background (read repair).

### Key flow: a write with one replica down

```mermaid
sequenceDiagram
  participant C as Client
  participant CO as Coordinator
  participant A as Replica A
  participant B as Replica B
  participant X as Replica C (down)
  participant H as Next node (hint)
  C->>CO: put(k, v)
  CO->>CO: hash(k) → preference list [A, B, C]
  par write to N=3 replicas
    CO->>A: write(k, v, version)
    CO->>B: write(k, v, version)
    CO->>X: write(k, v, version)
  end
  A-->>CO: ack
  B-->>CO: ack
  Note over CO: W=2 acks → success
  CO-->>C: OK
  X--xCO: timeout
  CO->>H: store hint for C
  H->>X: replay hint when C recovers
```

### Deep dives
- **Quorums.** With N replicas, write quorum W and read quorum R, **W + R > N** means every read overlaps the latest write. N=3, W=2, R=2 is the balanced default. W=1 makes writes more available and faster but risks reading stale data; W=3 is the most consistent but a single slow node fails the write.
- **Partitioning.** Consistent hashing with ~100–200 virtual nodes per physical node, so data spreads evenly and adding a node moves only ~1/N of the keys.
- **Replication.** Each key lives on the next N distinct physical nodes clockwise, placed across racks or zones.
- **Conflicts.** Last-write-wins on timestamps is simple but can drop concurrent writes. Vector clocks keep both versions and let the client merge.
- **Failure handling.** Gossip spreads membership and suspicion; hinted handoff covers temporary failures; Merkle-tree anti-entropy repairs long-lived divergence between replicas.
- **Hot keys.** Cache hot keys at the coordinator or client and spread reads across all replicas.
- **Storage engine.** An LSM tree turns random writes into sequential ones; Bloom filters keep reads from touching SSTables that don't have the key.

### Scaling, failure and monitoring
- **10×:** add nodes (virtual nodes rebalance automatically), and add zones for availability.
- **Bottlenecks:** compaction I/O, hot partitions, cross-zone latency for quorum writes.
- **Monitor:** p99 get/put latency, quorum failures, hinted-handoff backlog, compaction lag, disk use per node, replica divergence found by anti-entropy.

## Points a strong answer also covers
- State the availability target in nines and what it allows per year.
- Explain W + R > N with concrete N, W and R values and what changing each does.
- Draw replicas explicitly; a single storage box is a single point of failure.
- Size the cluster by both storage and QPS.
- Mention tombstones for deletes and why they're needed with eventual consistency.
