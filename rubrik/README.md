# Rubrik system design round (HLD + LLD)

Model answers for the system design questions reported at Rubrik, prepared for a **G6** loop (SWE II / SDE-2 level). They come from G6, L4 and SDE-2 reports, lower-level reports (G5, new grad, intern), and the sample question in Rubrik's own Interview Preparation Guide. Question 7 came from an engineering manager loop, so it's marked lower priority.

Every HLD answer follows the same order as a 45-minute round: clarifying questions → requirements → estimations → API → design → deep dives → scaling and failure. Every LLD answer has a class diagram, the patterns used *and why they fit*, thread safety, and runnable C++ with tests.

All diagrams are PNGs on a white background, with the `.mermaid` source next to each.

## What Rubrik's round is like
- Infrastructure and data movement, not consumer apps: candidates say it differs from "design Twitter".
- It can be built from your own resume, and it's sometimes deliberately vague with a quiet interviewer. Drive it yourself.
- Rubrik's guide grades scoping and back-of-the-envelope estimates on their own. Requirements first, numbers before technologies.
- The guide names five LLD patterns to know: Strategy, Observer, Factory, Builder, Singleton.

## HLD

| # | Question | Reported by | Number to memorize |
|---|---|---|---|
| 1 | [Highest-occurring word across GitHub repos](hld/01-word-counter/) | SWE India, 2.5 yrs, Apr 2026 | 1 PB/day ≈ 12 GB/s |
| 2 | [Transfer a huge file or dataset over the wire](hld/02-huge-data-transfer/) (also "FTP/rsync-like transfer") | Recurring (2-yr candidate) | 1 TB over 10 Gbps ≈ 15 min |
| 3 | [Log and data collection pipeline](hld/03-log-collection/) | SWE, 2.5 yrs, 2025 | Kafka partitions = throughput ÷ 10 MB/s |
| 4 | [Distributed unique ID generator](hld/04-unique-id/) | Rubrik prep guide sample | 41 bits of ms ≈ 69 years |
| 5 | [Publish–subscribe message queue](hld/05-message-queue/) | Fresher question list | storage = rate × retention × replicas |
| 6 | [Design and implement a file system](hld/06-file-system/) (with [runnable C++](hld/06-file-system/mini_fs.cpp)) | New grad, Sep 2025 | 4 KB blocks → max file ≈ 4 TB |
| 7 | [Feature flag configuration store](hld/07-feature-flag-store/) · *lower priority* | Engineering manager loop | 50M checks/s → evaluate in-process |
| 8 | [Degree of LinkedIn connection](hld/08-linkedin-degree/) | L4 (SWE II) loop, the G6 equivalent | 500 → 250K → 125M per degree |
| 9 | [Synchronise two huge in-memory hash maps](hld/09-hashmap-sync/) (with [runnable C++](hld/09-hashmap-sync/hashmap_sync.cpp)) | "Multithreading / Distributed Systems" round | best bucket ≈ 5 keys → ~1 GB, not 32 GB |

## LLD

| # | Question | Patterns | Code |
|---|---|---|---|
| 1 | [Workday-style HR system](lld/01-hr-system/) | Strategy, Factory, Observer, Facade | [hr_system.cpp](lld/01-hr-system/hr_system.cpp) |
| 2 | [Pluggable cache](lld/02-pluggable-cache/) | Strategy, Factory, Builder; sharding | [cache.cpp](lld/02-pluggable-cache/cache.cpp) |
| 3 | [Text editor with undo/redo](lld/03-text-editor/) | Command; gap buffer | [editor.cpp](lld/03-text-editor/editor.cpp) |
| 4 | [Logical memory unit](lld/04-logical-memory-unit/) | Strategy (LRU, FIFO, CLOCK) | [memory_unit.cpp](lld/04-logical-memory-unit/memory_unit.cpp) |
| 5 | [Car and truck parking lot](lld/05-parking-lot/) | Factory, Strategy; fragmentation | [parking_lot.cpp](lld/05-parking-lot/parking_lot.cpp) |

Build any of them with `g++ -std=c++17 -Wall -pthread <file>.cpp -o out && ./out`. Each `main` runs its own tests and prints `OK`.

## Related practice
- The concurrency side of LLD questions 4 and 5, and the System Coding rounds (bounded queue, thread pool, reader–writer lock, job scheduler, backup dependency graph, shared playground, worker-node tasks, concurrent linked list): [CPP-Concurrency](https://github.com/kritikarag/CPP-Concurrency).
- The daily mocks in [`mocks/`](../mocks/): the unique ID generator (day 3), web crawler (day 11) and key-value store (day 12) overlap with Rubrik's themes.

## Sources
- [Rubrik Interview Experience, Software Engineer, 2.5 yrs, 2025](https://leetcode.com/discuss/post/6608208/)
- [Rubrik G5 Interview Experience, 2025](https://leetcode.com/discuss/interview-experience/6794886)
- [SWE (L4) Interview Experience at Rubrik, 2025](https://leetcode.com/discuss/interview-experience/6730864/)
- [Rubrik questions collected (CodingKaro)](https://www.codingkaro.in/jobs-internships/leetcode-interview-experience/Rubrik)
- [Rubrik fresher interview questions (lets-code)](https://www.lets-code.co.in/previousyearcodingquestion/rubrik-previous-year-coding-questions/)
- [Blind: Rubrik system design help (2 years' experience)](https://www.teamblind.com/post/rubrik-system-design-help-mvrwzlt4)
- [Blind: Rubrik system design help](https://www.teamblind.com/post/rubrik-system-design-help-wxybrzsr)
- [Blind: interviews at Rubrik India](https://www.teamblind.com/post/interviews-at-rubrik-india-dberwdqf)
- [Rubrik SDE winter internship (OA Helper)](https://www.oahelper.in/interview-experience/MTgxMQ)
- [My interview experience at Rubrik (Medium)](https://medium.com/@viveksingh244024/my-interview-experience-at-rubrik-for-a-software-engineering-role-d0b0316e3637)
- [Rubrik interview questions (Live Cohort by Pradeep)](https://livecohortbypradeep.com/rubrik-interview-questions)
- Rubrik Interview Preparation Guide, V.3
