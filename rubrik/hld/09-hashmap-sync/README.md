# Rubrik HLD · Synchronise two huge in-memory hash maps

**Reported:** Rubrik round titled "Multithreading / Distributed Systems". Two nodes, one in the USA and one in Europe, each hold a ~32 GB hash map of `key → (data, version)`. Make them identical. At most 5% of entries differ. Higher version wins; on equal versions with different data, the USA copy wins; every key exists on both sides. Data transfer is very expensive, local computation is cheap, it runs in the background, and must finish within a few hours.

**Number to memorize:** with 5% of keys differing, the best bucket size is **about 5 keys** (a bucket of 5 is clean 0.95⁵ ≈ 77% of the time), costing **~3.4 bytes per key**, about **1 GB** in total instead of 32 GB.

**Runnable code:** [hashmap_sync.cpp](hashmap_sync.cpp) simulates both nodes, counts every byte that would cross the network, and sweeps bucket sizes so you can see the trade-off measured. Solution 2 runs the protocol on several threads.

## Model solution

### The core idea
Never send data to *find* differences. Send small fingerprints, find the ~5% of keys that differ, then send real data only for those.

### Steps
1. **Fingerprint every entry locally:** a 64-bit hash of `(key, version, data)`. Equal fingerprints mean equal entries.
2. **Line up the keys without sending them:** both nodes sort their keys by `hash(key)` (ties broken by the key). Since both hold the same keys, position *i* is the same key on both sides, so fingerprints can be sent in order with no keys attached.
3. **Compare in small buckets:** one 8-byte hash per bucket of B keys; only buckets whose hashes differ are expanded into per-key fingerprints.
4. **Resolve each differing key:** exchange just the versions (4 bytes each). If `usaVersion >= euVersion` the USA copy wins (this covers both "USA newer" and "equal versions, USA is the source of truth"); otherwise Europe's does. Each differing value crosses the network once, in one direction.
5. **Multithreading:** split the sorted key range into chunks, one per thread; each thread hashes and compares its own chunk, so no locks are needed.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Keys | 32 GB ÷ ~100 B per entry | ~300M |
| Naive per-key fingerprints | 300M × 8 B | ~2.4 GB |
| Buckets of 5: bucket hashes | 8 B ÷ 5 per key | 1.6 B/key |
| Buckets of 5: expanding dirty ones | 23% dirty × 8 B per key | ~1.8 B/key |
| Total | ~3.4 B/key × 300M | **~1 GB** |
| Values actually sent | 5% × 300M | ~15M values |

### The trap: Merkle trees
A Merkle tree over millions of keys sounds like the textbook answer, but with 5% of keys differing at random, nearly every large bucket contains at least one difference, so you end up expanding almost everything. Big buckets cost about the same as checking every key. Saying *why* is a strong signal. When differences are rare (say 0.01%), whole subtrees match and a Merkle tree does win: the right structure depends on the discrepancy rate.

### Points to raise yourself
- **Fingerprint size:** 64 bits makes an accidental match about 1 in 10¹⁹ per comparison; 32 bits is not safe at 300M keys.
- **Live writes during sync:** snapshot first, or sync up to a version watermark and catch up afterwards.
- **Large values that differ slightly:** send a binary diff (rsync-style), not the whole value.
- **Retries:** chunk the transfer so a failure resends one chunk, and make applying updates idempotent.
- **Spill to disk:** if the sorted fingerprint arrays don't fit alongside the map, write them to the fast local disk.
