# Rubrik HLD · Distributed unique ID generator

**Reported:** the sample System Design question in Rubrik's own Interview Preparation Guide ("Design a distributed system that generates unique IDs at a very large scale"), and cited by a 2-year-experience candidate as a recurring question.

**The full model solution is already in this repo:** [Day 3 · Distributed unique ID generator](../../../mocks/day-03-unique-id-generator/). Start there: requirements, estimates, the Snowflake bit layout, both diagrams and the deep dives. This page adds what to say when the question comes from Rubrik.

**Number to memorize:** **41 bits of milliseconds ≈ 69 years.**

## Rubrik-flavoured follow-ups

### "Our IDs name backup snapshots. What changes?"
- **Sortable by time matters more than usual.** Restores, retention and expiry all ask "which snapshots are older than X?". Snowflake IDs sort by creation time, so a range scan on the ID answers that without a separate timestamp index.
- **Many independent clusters.** Each Rubrik cluster runs at a customer site, often offline from the others. Put a cluster ID in the bits instead of a data-center ID, and lease worker IDs locally inside each cluster. No coordination crosses sites.
- **Bit budget.** If you need more cluster bits, take them from the sequence (fewer IDs per millisecond per worker) or switch to 128-bit IDs.

### "Can we just use UUIDs?"
- **UUIDv4 (random):** no coordination at all, but 128 bits, and random order scatters inserts across a B-tree index, which hurts write performance.
- **UUIDv7:** a timestamp in the high bits plus randomness. Time-sortable, no worker-ID leasing, 128 bits. A good answer when 128 bits is acceptable; say so as the trade-off.

### "A client retries after a timeout. Does it get two IDs?"
- Yes, and that's correct for an ID service: two calls, two IDs. The *caller* makes its own operation idempotent, for example with a request key mapped to the snapshot ID it already created.

### "The clock jumps back by 5 seconds."
- Small jumps: wait until the clock passes the last timestamp used. Large jumps: stop issuing IDs on that worker and alert. Never issue an ID with a timestamp smaller than the last one, or uniqueness breaks.

## Points a strong answer also covers
- Name the approach in the first minute ("Snowflake-style, 64 bits, no shared state") and give the bit layout.
- Connect "sortable by time" to a real query: retention and expiry of snapshots.
- Offer UUIDv7 as the alternative when the interviewer pushes on worker-ID management.
