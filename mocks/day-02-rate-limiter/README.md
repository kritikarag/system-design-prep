# Day 2 · Rate limiter

**Phase:** Warm-up

**Number to memorize:** 1 day ≈ 10⁵ s, so **1B requests/day ≈ 10K QPS**. 10B/day is 100K QPS.

## Model solution

### Requirements
- **Functional:** limit requests per user ID, or per IP for anonymous traffic, with rules set per endpoint. Throttled clients get **429** + `Retry-After`.
- **Non-functional:** < 10 ms added at p99; accurate across many gateway servers; highly available; fails open by default, fails closed for login and OTP.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Requests per day | 100M DAU × 100 requests | 10¹⁰ |
| Average QPS | 10¹⁰ ÷ 10⁵ s | 100K |
| Peak QPS | × 3 | ~300K |
| Redis ops | ~2 per check | ~600K ops/s |
| Shards | 600K ÷ ~100K per node | **~8** |
| Memory | 100M keys × 100 B × 2 windows | ~20 GB (small) |

Throughput forces sharding, not memory.

### API and data model
- `checkLimit(client_key, endpoint) → {allowed, remaining, retry_after}`
- **Rule:** `{endpoint, limit_by: user | ip, limit: 100, window: 60s}`, stored in a config store and cached in the gateway.
- **Counter:** Redis key `rl:{user_id}:{endpoint}:{window_start}` with a TTL of 2 windows.

### High-level design

```mermaid
flowchart LR
  C[Client] --> LB[Load balancer]
  LB --> GW[API gateway fleet<br/>+ rate-limit middleware]
  RS[(Rules config store)] -->|cached, hot-reload| GW
  GW -->|atomic Lua script<br/>key by hash user_id| RC[(Redis Cluster<br/>~8 sharded primaries<br/>+ failover replicas)]
  RC -->|count| GW
  GW -->|allowed| BE[Backend services]
  GW -->|over limit: 429 + Retry-After| C
  GW -.-> M[Metrics: 429 rate per endpoint,<br/>Redis p99, fail-open count]
```

**Request flow**
1. The request reaches the gateway.
2. The gateway looks up the rule in its local cache.
3. It runs one atomic script on the right Redis shard, which returns the count.
4. Within the limit, the request goes to the backend. Over it, the client gets a 429.

### Key flow

```mermaid
sequenceDiagram
  participant C as Client
  participant G as Gateway middleware
  participant R as Redis shard (hash user_id)
  participant B as Backend
  C->>G: request (user_id, endpoint)
  G->>G: look up rule in local cache
  G->>R: EVAL sliding-window Lua (INCR curr, read prev, TTL)
  alt Redis answers within 5 ms
    R-->>G: estimated count
    alt count ≤ limit
      G->>B: forward request
      B-->>C: response + X-RateLimit-Remaining
    else over limit
      G-->>C: 429 Too Many Requests + Retry-After
    end
  else Redis timeout
    Note over G: fail open for normal APIs,<br/>fail closed for login and OTP
  end
```

### Deep dives
- **Algorithm: sliding-window counter.** `estimate = curr + prev × (1 − elapsed / window)`. Two counters per key, cheap, and it fixes the fixed-window burst at the boundary. A sliding log is exact but stores every timestamp (~100× the memory). A token bucket is the other common answer and suits APIs that should allow bursts.
- **Race conditions.** No locks. Put read-and-increment in one Lua script (or a single INCR) so Redis runs it atomically.
- **Scaling.** Shard by `hash(user_id)` so all of a user's keys live on one node. **Replicas add read capacity and failover; shards add write capacity.**
- **Failure.** If Redis takes longer than ~5 ms, fail open for normal APIs and fail closed for login and OTP. Unlimited login attempts allow brute-force and credential stuffing and overload an expensive path.
- **Hot keys.** For one abusive client, keep a small local in-memory pre-check in the gateway before calling Redis.

### Wrap-up
- **Bottleneck:** the Redis round trip.
- **Monitor:** 429 rate per endpoint, Redis p99 latency, how often the limiter fails open.
- **Revisit:** multi-region limits, via a per-region budget or eventual sync.

## Points a strong answer also covers
- Name 429 and `Retry-After` / `X-RateLimit-*` headers.
- Put Redis in the numbered request flow, not just in the box diagram.
- Keep rules in a config store with hot reload, not hardcoded in the gateway.
- State the latency budget and cross-server correctness as requirements.
