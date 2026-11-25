# Rubrik HLD · Transfer a huge file or dataset over the wire

**Reported:** cited by a 2-year-experience candidate as one of the two recurring Rubrik design questions, and again as "how would you transfer a huge amount of data by wire". A senior variant asks for `scp` of a 1 TB file. This is Rubrik's core business: moving backups between sites and to the cloud.

**Number to memorize:** **1 TB over 10 Gbps ≈ 15 minutes at line rate**, because 8 × 10¹² bits ÷ 10¹⁰ bits/s = 800 s.

## Model solution

### Clarifying questions
| Question | Assumption for this answer |
|---|---|
| One huge file, or many files? | One 1 TB file first; a 100 TB dataset as the follow-up |
| Where to where? | Data center in India to a cloud region in the US: ~200 ms round trip |
| Link speed? Shared with production traffic? | 10 Gbps, shared: we may use at most 70% |
| Does the destination already hold an older copy? | Sometimes (yesterday's backup), so sending only what changed matters |
| Integrity, encryption, resume after failure? | All required |

### Requirements
- **Functional:** copy the data so the destination is byte-for-byte identical; resume after any failure without starting over; report progress.
- **Non-functional:** use the available bandwidth well; never corrupt data silently; encrypted in transit; don't starve production traffic; a failed transfer never leaves a half-written file under the real name.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Time at line rate | 1 TB = 8 × 10¹² bits ÷ 10¹⁰ bits/s | 800 s ≈ **13 min** |
| At our 70% cap | 800 s ÷ 0.7 | **~20 min** |
| One TCP stream's limit | window ÷ RTT = 4 MB ÷ 0.2 s | **20 MB/s = 160 Mbps**, only 1.6% of the link |
| Window needed for one stream | bandwidth × RTT = 10 Gbps × 0.2 s = 2 Gb | **250 MB** (bandwidth-delay product) |
| Streams needed with 4 MB windows | 7 Gbps ÷ 160 Mbps | **~45 parallel streams** |
| Chunks | 1 TB ÷ 8 MB | **125,000 chunks**; manifest = 125K × 32-byte hashes ≈ 4 MB |
| 100 TB dataset | 100 × 20 min | ~33 hours; at petabyte scale, shipping disks (e.g. AWS Snowball) wins |
| With incremental backup | if 5% changed: 1 TB × 0.05 | ~50 GB ≈ **1 minute** |

### API (between sender and receiver agents)
- `START {transfer_id, file_size, chunk_size, [chunk hashes]}` → `NEED {chunk indexes}`
- `PUT_CHUNK {transfer_id, index, offset, hash, bytes}` → `ACK index` or `NACK index`
- `FINISH {transfer_id, whole_file_hash}` → `DONE` or `MISMATCH {chunks}`
- `GET /transfers/{id}` → progress: chunks done, bytes per second, ETA.

### High-level design

![Architecture](architecture.png)

*Source: [architecture.mermaid](architecture.mermaid)*

**How a transfer flows**
1. The sender splits the file into 8 MB chunks and hashes each one.
2. It sends a **manifest**, the list of chunk hashes, over a control channel.
3. The receiver checks which chunks it already has: from an interrupted earlier attempt, or because the same content exists from an older backup. It replies with the list it **needs**.
4. The sender compresses and encrypts only the needed chunks and sends them over **many parallel TCP streams**, throttled by a token bucket so production traffic still gets its share.
5. The receiver checks each chunk's hash and writes it **at its offset** (`pwrite`) into a preallocated `dst.tmp`, then acks it. The ack is recorded in the manifest, which is what makes resume possible.
6. When all chunks are acked, the receiver checks the whole-file hash, calls `fsync`, and **renames** `dst.tmp` to the real name in one atomic step.

### Key flow

![Flow](flow.png)

*Source: [flow.mermaid](flow.mermaid)*

### Deep dives
- **Why one stream isn't enough.** TCP can only have one window of unacknowledged data in flight per round trip. At 200 ms RTT and a 4 MB window, that's 20 MB/s no matter how fast the link is. Fixes: many parallel streams (simplest, and works everywhere), bigger TCP buffers and a modern congestion control like BBR, or a UDP-based protocol with its own reliability (what tools like Aspera do).
- **Resume.** The manifest records each chunk as pending, sent or acked, so after a crash or network drop the sender asks `NEED` again and sends only what's missing. Writing a chunk at its offset is idempotent: sending it twice is harmless.
- **Dedup (the Rubrik angle).** With fixed 8 MB chunks, inserting one byte near the start shifts every later chunk, so nothing matches yesterday's copy. **Content-defined chunking** (cut where a rolling hash of the bytes hits a pattern, as in rsync) keeps boundaries stable, so only the chunks around the edit change.
- **Integrity at two levels.** A per-chunk hash catches corruption in transit and lets you retry just that chunk. The whole-file hash, or a Merkle tree over the chunk hashes, proves the final file is complete and in the right order.
- **Order of compress and encrypt.** Compress first, then encrypt: encrypted data looks random and won't compress. Skip compression for data that's already compressed.
- **Disk can be the bottleneck.** 10 Gbps is 1.25 GB/s. A single HDD writes ~200 MB/s, so the receiver stripes writes across disks or uses SSDs, and the sender reads ahead so the network never waits for the disk (the reader/writer pipeline from problem 26 in your CPP-Concurrency repo).
- **Many files instead of one.** Tiny files kill throughput through per-file overhead. Pack them into larger bundles, or pipeline many files over the same streams.

### Scaling, failure and monitoring
- **100 TB or more:** run many sender/receiver pairs in parallel on separate machines, each with a slice of the files; at petabyte scale, compare against shipping disks.
- **Failures:** network drop → reconnect and resume; corrupt chunk → NACK and resend; receiver crash → `dst.tmp` plus the manifest survive; sender crash → restart reads the manifest.
- **Monitor:** throughput vs cap, retransmits, NACK rate, dedup ratio (bytes skipped), ETA, disk queue depth.

## Points a strong answer also covers
- Do the bandwidth-delay arithmetic out loud: it's what shows you understand why the naive `scp` is slow.
- Separate the control channel (manifest, acks) from the data channels.
- Say "write to a temp file, verify, fsync, rename": the same crash-safety pattern as in your file-copy problems.
- Bring up dedup and incremental transfer: it ties the answer to what Rubrik actually does.
