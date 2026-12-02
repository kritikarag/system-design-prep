# Rubrik HLD · Degree of LinkedIn connection

**Reported:** "Find the degree of LinkedIn connection": the connection distance between two users in a graph of up to a billion users. Listed on [livecohortbypradeep.com](https://livecohortbypradeep.com/rubrik-interview-questions) without a level; the report it came from was an **L4 (SWE II)** loop, the SWE II level that matches G6, so treat it as a likely question. It also works as an algorithm question: bidirectional BFS.

**Number to memorize:** with ~500 connections each, **2nd degree ≈ 250K people, 3rd degree ≈ 125M**. That growth is why a plain BFS from one side fails.

## Model solution

### Clarifying questions
| Question | Assumption |
|---|---|
| What do we return? | 1st, 2nd, 3rd, or "3rd+", like LinkedIn shows |
| Directed (follow) or mutual (connect)? | Mutual connections: an undirected graph |
| How fresh? | A new connection may take a few seconds to affect results |
| Traffic? | Shown on every profile view: ~100K queries/s at peak |

### Requirements
- **Functional:** `degree(A, B)` → 1, 2, 3 or "3+"; add and remove connections.
- **Non-functional:** answer in under ~100 ms; scale to 1B users; tolerate shard failures.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Edges | 1B users × 500 connections | 5 × 10¹¹ list entries (each edge stored on both users) |
| Graph size | 5 × 10¹¹ × 8 B per id | **~4 TB**: sharded in memory |
| Shards | 4 TB ÷ ~40 GB per machine | **~100**, × 3 replicas |
| One side's BFS to depth 3 | 500³ | **125M users**: far too many per query |
| Bidirectional, depth 1 + 2 | 500 from A, 250K from B, then a set check | ~250K ids touched: feasible |
| Better: depth 1 + 1, then check edges between them | 500 + 500 lists | ~500 batched lookups |

### API
- `GET /degree?from=A&to=B` → `{ "degree": 1 | 2 | 3 | "3+" }`
- `POST /connections {a, b}` · `DELETE /connections/{a}/{b}`

### High-level design

![Architecture](architecture.png)

*Source: [architecture.mermaid](architecture.mermaid)*

**How a query works**
1. **Degree 1:** is B in A's connection list? One lookup (lists are sorted, so binary search).
2. **Degree 2:** do A and B share a connection? Intersect the two sorted lists: about 500 + 500 steps.
3. **Degree 3:** is any of A's connections directly connected to any of B's? Fetch the connection lists of A's 500 connections in batched calls to the shards, and check each against B's list (held as a hash set). About 250K checks, all in memory.
4. Otherwise: "3+". Cache the result for the pair with a short TTL.

### Deep dives
- **Why bidirectional.** Searching from both ends meets in the middle: two searches of depth 1–2 instead of one of depth 3, so ~250K ids instead of 125M.
- **Expand the smaller side.** If B has 30,000 connections and A has 200, expand from A. This also handles **super-nodes** (accounts with millions of connections): never expand them; at most check membership against them.
- **Batching across shards.** The connection lists for 500 users live on many shards. Group the ids by shard and send one multi-get per shard in parallel, so a query makes ~100 parallel calls, not 500 serial ones.
- **Precomputation trade-off.** Storing every user's 2nd-degree set would take 1B × 250K ids: impossible. Compute online, cache hot pairs.
- **Writes.** A new connection updates both users' lists, which may be on different shards; do both with retry (eventual consistency is fine), then publish an event that invalidates cached pairs involving either user.

### Scaling, failure and monitoring
- **More users:** add shards; consistent hashing keeps data movement small.
- **Failures:** a shard is down → read from a replica; if a part of the frontier can't be fetched in time, answer "3+" rather than block.
- **Monitor:** query latency percentiles, frontier sizes, cache hit rate, super-node hits.

## Points a strong answer also covers
- Do the 500 → 250K → 125M growth out loud: it's the whole argument for bidirectional search.
- Store connection lists sorted, so degree 2 is a merge-style intersection.
- Name super-nodes and the "expand the smaller side" rule before being asked.
