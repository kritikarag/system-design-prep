# Rubrik HLD · Feature flag configuration store

**Reported:** "Design a feature flag configuration store" supporting percentage rollouts and customer-specific flags, for a read-heavy, write-light workload. Listed on [livecohortbypradeep.com](https://livecohortbypradeep.com/rubrik-interview-questions) without a level; the report it came from was an **engineering manager** loop, so treat it as lower priority for SDE 1.

**Number to memorize:** flag checks happen on every request, so **evaluate in-process**: 10K servers × 1K requests/s × 5 checks = **50M evaluations/s**, which no remote service should take.

## Model solution

### Clarifying questions
| Question | Assumption |
|---|---|
| What kinds of flags? | On/off, percentage rollout, allow-list of customers, rules by attributes (plan, region) |
| How fast must a change reach every server? | Within ~10 seconds |
| Must a user see the same answer on every request? | Yes: a user in the 10% stays in the 10% |
| What if the flag service is down? | Apps keep working with the last config they had |
| Audit and rollback? | Every change recorded; roll back to any earlier version |

### Requirements
- **Functional:** create and update flags with targeting rules; evaluate `isEnabled(flag, context)`; percentage rollouts; per-customer overrides; history and rollback.
- **Non-functional:** reads must be very cheap and never fail; writes rare but propagated quickly; bucketing stable; one bad config change must be easy to undo.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Evaluations | 10K servers × 1K req/s × 5 flags | **50M/s**: in memory, in the app |
| Config size | 5,000 flags × ~2 KB of rules | **~10 MB**: fits in every server's memory |
| Writes | a few hundred changes a day | ~0.01/s: trivial for any database |
| Full snapshot to every server per change | 10 MB × 10K | 100 GB: too much, so send **deltas** |
| Delta per change | ~2 KB × 10K servers | ~20 MB per change: fine |

### API
- **Admin:** `PUT /flags/{key}` with `{enabled, rules, rolloutPercent, allowCustomers}` → new version; `POST /flags/{key}/rollback?to=41`; `GET /flags/{key}/history`.
- **Distribution:** `GET /config?sinceVersion=41` → delta, or a full snapshot if too far behind; `GET /config/stream` → pushes the latest version number.
- **SDK (in the app):** `isEnabled(flagKey, {customerId, userId, plan, region}) → bool`.

### High-level design

![Architecture](architecture.png)

*Source: [architecture.mermaid](architecture.mermaid)*

**How a change flows**
1. An admin changes a flag. The config service validates it, writes a **new version** to the database (old versions are kept) and records who changed what.
2. A publisher builds the new snapshot and a delta from the previous version, stores them (object store behind a CDN), and announces "latest version is 42" on a change stream.
3. Each app's **SDK** hears about version 42, fetches the delta, and swaps its in-memory rules atomically. It also saves them to local disk as the last known good config.
4. Application code calls `isEnabled`, which the SDK answers from memory in about a microsecond, with no network call.

### Deep dives
- **Stable percentage rollout.** `bucket = hash(flagKey + ":" + userId) mod 100`; the user is in if `bucket < rolloutPercent`. Same user, same answer every time, on every server. Raising 10% to 20% only *adds* users. Including the flag key in the hash means different flags pick different 10% slices.
- **Rule order.** Evaluate in a fixed order: kill switch → explicit customer allow/deny list → attribute rules → percentage rollout → default. Write it down; ambiguity here causes real incidents.
- **Never failing reads.** If the service is down at startup, load the disk copy; if there's none, use the default compiled into the code. The flag service being down should never take an app down.
- **Ordering of updates.** Versions only go up; an SDK ignores anything older than what it has. A missed delta is detected by a gap in versions, and fixed by fetching a full snapshot.
- **Thundering herd.** 10K servers fetching at the same instant after a change: serve snapshots from a CDN, and add a small random delay before fetching.
- **Safe changes.** Validation before publish, a staged rollout of the config itself (1% of servers first), and one-click rollback to the previous version.

### Scaling, failure and monitoring
- **More flags or tenants:** split config per service or per tenant so each SDK downloads only what it needs.
- **Failures:** database down → no new changes, but every app keeps its current config; stream down → SDKs fall back to polling every 30 s.
- **Monitor:** how many servers are on the latest version (propagation lag), evaluation counts per flag (find dead flags to delete), change frequency, rollbacks.

## Points a strong answer also covers
- Say early that evaluation happens **inside the app**, and show the 50M/s arithmetic that forces it.
- Explain stable bucketing with the hash formula.
- Design for the config service being down: last-known-good on disk, then code defaults.
