# Rubrik LLD · Pluggable cache

**Reported:** fresher question list. Listed discussion points: a swappable eviction strategy interface, an LRU implementation with a hash map and doubly linked list, and making the cache thread-safe without a single global lock.

**Code:** [cache.cpp](cache.cpp), with LRU, LFU and FIFO policies, sharding, a builder and tests.
Build with `g++ -std=c++17 -Wall -pthread cache.cpp -o cache && ./cache`.

## Model solution

### Clarifying questions
| Question | Assumption |
|---|---|
| Which eviction policies? | LRU, LFU, FIFO now; more later without changing the cache |
| Can the policy change at runtime? | Chosen when the cache is built |
| Keys and values? | Strings here; templates in real code |
| Many threads? | Yes, heavily read |
| Expiry (TTL)? | Follow-up |

### Requirements
- **Functional:** `get`, `put`, `remove`; evict one entry when full according to the chosen policy.
- **Non-functional:** O(1) for every operation; new policies plug in without editing the cache; many threads without one global bottleneck.

### Class diagram

![Class diagram](classes.png)

*Source: [classes.mermaid](classes.mermaid)*

### How the pieces fit
- The **cache** stores the data. The **policy** only tracks keys and answers one question: *which key goes next?* The cache tells the policy about every insert, read and removal.
- **LRU:** a doubly linked list ordered by last use plus a map from key to its list node. A read moves the node to the front (`splice`, O(1)); the victim is the back.
- **FIFO:** the same list, but reads don't move anything.
- **LFU in O(1):** keys grouped into lists by use count. A read moves a key from count *n* to *n + 1*; the victim is the oldest key in the lowest-count list.

### Patterns and why each fits
| Pattern | Where | Why here |
|---|---|---|
| **Strategy** | `EvictionPolicy` and its three classes | The eviction rule is the part that varies. A new policy (e.g. random, ARC) is a new class; the cache doesn't change. |
| **Factory** | `makePolicy(name)` | Config says `"lfu"`; one function maps names to classes. |
| **Builder** | `CacheBuilder` | Several optional settings (capacity, shards, policy, later TTL); one readable chain, validated in `build()`. |

### Thread safety without one global lock
- **Why a read-write lock doesn't help:** in LRU and LFU, every `get` *changes* the policy's order, so every operation is a write.
- **Sharding:** split the cache into N shards by `hash(key) % N`, each with its own mutex, data and policy. Threads touching different shards never wait for each other.
- **The trade-off:** eviction is per shard, so it's approximately LRU overall, not exactly. With 16 shards and many keys, the difference rarely matters; say it out loud.
- **Further:** for read-heavy caches, approximate LRU (sample a few keys and evict the oldest, as Redis does) or the CLOCK algorithm avoids touching a shared list on every read.

### Extensions to mention
- **TTL:** store an expiry time per entry; check it on `get` (lazy) and sweep occasionally in the background.
- **Loading:** a `getOrLoad(key, loader)` that makes sure only one thread loads a missing key; the others wait (the same idea as the page cache in problem 27 of your CPP-Concurrency repo).
- **Metrics:** hit rate, evictions per shard, shard imbalance.

## Points a strong answer also covers
- Separate "storing values" (cache) from "choosing a victim" (policy) in the first few minutes.
- Explain why `get` is a write for LRU, and therefore why a reader-writer lock is the wrong tool.
- Offer sharding and name its cost (approximate global order).
