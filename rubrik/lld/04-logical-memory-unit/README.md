# Rubrik LLD · Logical memory unit

**Reported:** G5 (SDE 1), May 2025, asked as "LLD plus concurrency": a CPU requests a page by `pageId`; if it's in logical memory, return it, otherwise fetch it from physical memory. The unit keeps all entries of a page, and can return the most recent entry or the k most recent. The interviewer then asked how to make it thread-safe.

**Code:** [memory_unit.cpp](memory_unit.cpp), with LRU, FIFO and CLOCK replacement, dirty-page write-back, k-latest entries and tests.
Build with `g++ -std=c++17 -Wall -pthread memory_unit.cpp -o mmu && ./mmu`.

**The concurrency-first version** of the same problem, where page faults don't hold the lock and the same page is never loaded twice at once, is problem 27 in your CPP-Concurrency repo: [27_page_cache.cpp](https://github.com/kritikarag/CPP-Concurrency/blob/main/problems/level3/27_page_cache.cpp). This page is the class design.

## Model solution

### Clarifying questions
| Question | Assumption |
|---|---|
| What is an "entry"? | Each write to a page appends a value; reading returns the latest |
| How many pages fit in logical memory? | A fixed number of frames, set at start-up |
| Which page leaves when memory is full? | Configurable: LRU, FIFO or CLOCK |
| Must writes survive eviction? | Yes: dirty pages are written back first |

### Requirements
- **Functional:** `read(pageId)` → latest entry; `write(pageId, value)`; `latest(pageId, k)` → k newest entries; load on a miss, evict when full.
- **Non-functional:** O(1) lookups; the replacement policy is swappable; no lost writes; safe with many threads.

### Class diagram

![Class diagram](classes.png)

*Source: [classes.mermaid](classes.mermaid)*

### How it works
- **Page table:** a hash map from `pageId` to the frame holding it. A hit is one lookup.
- **Page fault:** if the page isn't resident and memory is full, ask the policy for a **victim**; if the victim is **dirty**, save it to the backing store first; then load the requested page.
- **Entries:** each frame keeps the page's entries oldest-first, so the latest is the last element and the k latest are the last k, read backwards.

### Patterns and why each fits
| Pattern | Where | Why here |
|---|---|---|
| **Strategy** | `ReplacementPolicy`: LRU, FIFO, CLOCK | The eviction rule is what interviewers vary ("what if we used FIFO?"). Swapping it is one constructor argument. |
| **Dependency injection** | `BackingStore` interface | The memory unit doesn't care whether pages come from a disk, the network or a test fake. |

### The three policies in one sentence each
- **LRU:** evict the page used longest ago. A list plus a map, O(1), but every hit moves a list node.
- **FIFO:** evict the page loaded longest ago. Cheaper, but a hot page loaded early gets evicted anyway.
- **CLOCK:** pages sit in a circle with a "used recently" bit; a hand sweeps round, clears set bits (a second chance) and evicts the first page whose bit was already clear. Close to LRU without reordering a list on every hit, which is why operating systems use it.

### Thread safety
- **First answer (this code):** one mutex around every public method. Correct and simple.
- **The problem with it:** a page fault holds the lock while reading the slow backing store, so every thread waits for every fault.
- **Better (problem 27):** before unlocking, mark the frame as *loading*; load without the lock; re-lock, fill the frame and notify. A second thread asking for the same page waits on a condition variable instead of loading it again. A page that's loading or being written back can't be evicted.
- **Further:** shard the page table by `pageId`, with one lock per shard.

### Extensions to mention
- Pinning: hand out a page and stop it from being evicted until the caller releases it.
- Prefetching: on a fault for page *p*, also start loading *p + 1*.
- Thrashing: when the working set doesn't fit, nearly every access faults; measure the hit rate and alert.
- Real hardware adds a TLB, a small cache of page-table entries in front of the page table.

## Points a strong answer also covers
- Draw the page table, frames and backing store, and walk one hit and one page fault.
- Mention dirty pages and write-back before being asked.
- Present the single-lock version first, then explain why holding the lock during the fault is the bottleneck and how a "loading" state fixes it.
