# Day 3 · Distributed unique ID generator

**Phase:** Warm-up

**Number to memorize:** **41 bits of milliseconds ≈ 69 years**, because 2⁴¹ ≈ 2.2 × 10¹² and 1 year ≈ 3 × 10¹⁰ ms.

## Model solution

### Requirements
- **Functional:** return globally unique 64-bit IDs, roughly sortable by time, one at a time or in batches.
- **Non-functional:** ~300K IDs/s at peak; p99 < 1 ms (this sits in the path of every write); highly available, so one data center going down never stops ID generation; no single point of failure.
- **Decide early:** "unique and roughly ordered" is the requirement, not "random" and not strictly sequential. Uniqueness can't depend on a consistency trade-off.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Average rate | 10¹⁰ IDs/day ÷ 10⁵ s | 100K/s |
| Peak | × 3 | ~300K/s |
| Storage of IDs | 10¹⁰/day × 8 bytes (64 bits ÷ 8) × 365 × 10 years | ~300 TB, stored by the callers, not by this service |
| Timestamp bits | 2⁴¹ ms ≈ 2.2 × 10¹² ms ÷ 3 × 10¹⁰ ms/year | **~69 years** |
| Sequence bits | 2¹² = 4,096 IDs per ms per worker | 4M IDs/s per worker, far above need |
| Machine bits | 5 bits DC + 5 bits worker | 32 DCs × 32 workers |

### Bit layout (Snowflake-style, 64 bits)
| 1 bit | 41 bits | 5 bits | 5 bits | 12 bits |
|---|---|---|---|---|
| sign (0) | ms since a custom epoch | dc_id | worker_id | sequence |

### API
- `POST /ids?count=n` → `{ids: [...]}`. POST, because every call returns new values (not idempotent).
- Or skip the network entirely: embed the generator as a library in each service and lease a `worker_id` from a larger pool.

### High-level design

```mermaid
flowchart LR
  subgraph DC1[Data center 1, dc_id = 1]
    S1[Calling services] -->|POST /ids?count=n| LB1[Internal load balancer]
    LB1 --> G1[ID generators<br/>timestamp + dc + worker + sequence<br/>in memory, no shared state]
    NTP1[NTP time source] -.->|clock| G1
  end
  subgraph DC2[Data center 2, dc_id = 2]
    S2[Calling services] --> LB2[Internal load balancer] --> G2[ID generators]
  end
  subgraph DC3[Data center 3, dc_id = 3]
    S3[Calling services] --> LB3[Internal load balancer] --> G3[ID generators]
  end
  ZK[(ZooKeeper / etcd<br/>worker_id leases)] -->|lease worker_id at boot| G1
  ZK -->|lease worker_id at boot| G2
  ZK -->|lease worker_id at boot| G3
  G1 -.-> M[Metrics: IDs/s, clock-backward events,<br/>sequence exhaustion waits, lease failures]
```

**Request flow**
1. At boot, each generator leases a unique `worker_id` from ZooKeeper or etcd. This is the only coordination step.
2. A calling service sends `POST /ids` through its own data center's internal load balancer. There's no API gateway on this service-to-service path.
3. The generator builds each ID in memory from timestamp, `dc_id`, `worker_id` and sequence, in microseconds, with no lock and no shared state.
4. IDs go back to the caller. Each data center runs independently.

### Key flow

```mermaid
sequenceDiagram
  participant G as Generator (dc=1)
  participant Z as ZooKeeper / etcd
  participant C as Caller
  G->>Z: at boot, lease a free worker_id (TTL, renewed)
  Z-->>G: worker_id = 7
  C->>G: POST /ids?count=100
  loop for each ID
    G->>G: now = current ms
    alt now < last_ts (clock went backwards)
      G->>G: wait until now ≥ last_ts, or refuse and alert
    else now == last_ts
      G->>G: sequence += 1 (if 4,096 used, wait for next ms)
    else now > last_ts
      G->>G: sequence = 0
    end
    G->>G: id = (now − epoch) << 22 | dc << 17 | worker << 12 | sequence
  end
  G-->>C: 100 IDs, roughly time-ordered
```

### Deep dives
- **Why not a lock or a request ID.** A lock on every ID across replicas at 300K/s turns the service into one slow line. A request ID doesn't prevent two different requests from getting the same ID. Uniqueness has to come from the ID's structure.
- **The alternative: range allocation (ticket server).** Each replica runs one atomic `UPDATE counters SET next = next + 1000` in SQL to claim a block of 1,000 IDs, then hands them out from memory with no lock. The SQL high-water mark is the source of truth, so a restart can't re-issue a range. Don't keep the counter in a cache with async replication: losing the last increment produces duplicates. Range allocation gives compact, dense IDs but needs a highly available database; Snowflake needs no shared state at all.
- **Clock going backwards.** If NTP moves the clock back, the node waits until time passes `last_ts` again, or refuses to issue IDs and alerts for large jumps.
- **Sequence exhaustion.** After 4,096 IDs in one millisecond, wait for the next millisecond.
- **Worker ID safety.** Leases have a TTL and are renewed. A node that loses its lease stops issuing IDs, so two nodes never share a `worker_id`.
- **Availability across data centers.** Each DC has its own `dc_id` and generates independently, so losing one DC doesn't affect the others. Uniqueness and availability come together.

### Scaling, failure and monitoring
- **10×:** add workers (up to 32 per DC with 5 bits, or reassign bits: fewer DC bits, more worker bits).
- **Monitor:** IDs issued per second, clock-backward events and their size, sequence-exhaustion waits, lease renewal failures, p99 latency.

## Points a strong answer also covers
- Name the approach out loud before drawing ("Snowflake-style, no shared state") and give one reason.
- Show bits → bytes explicitly: 64 bits = 8 bytes.
- Draw all three data centers, the worker-ID source and the time source.
- Use POST for a call that returns new values each time.
