# Day 13 · File upload & thumbnail service

**Phase:** Warm-up

**Number to memorize:** size storage with the **average** file, never the maximum. 10M uploads/day × 2 MB average ≈ 20 TB/day; using the 5 GB maximum instead would be ~2,500× too high.

## Model solution

### Requirements
- **Functional:** upload files up to 5 GB with resume after a dropped connection; generate thumbnails for images and videos; download files and thumbnails.
- **Non-functional:** upload start < 200 ms; thumbnails ready within seconds (p99 < 30 s); downloads served from a CDN; 99.9% availability for upload and 99.99% for reads; 11-nines durability for stored files.
- **Out of scope:** sharing permissions, virus scanning details, video transcoding.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Uploads per day | 10M | ~100 uploads/s average, ~300 peak |
| Storage per day | 10M × 2 MB average | ~20 TB/day |
| 5 years | 20 TB × 365 × 5 | ~36 PB (object storage handles replication) |
| Reads | 20:1 read:write | ~2K reads/s average, ~6K peak |
| Download bandwidth | 2K/s × 2 MB | ~4 GB/s, mostly from the CDN |
| Thumbnails | 3 sizes × ~20 KB | ~60 KB per file, ~0.6 TB/day |
| Metadata cache | 20% of daily reads' metadata × ~1 KB | a few GB, fits in Redis |

### API
- `POST /uploads {name, size, type}` → `{file_id, upload_id, part_urls[]}` (presigned, ~10 MB parts)
- `POST /uploads/{file_id}/complete {parts: [{n, etag}]}` → 200
- `GET /uploads/{file_id}/parts` → parts already received, so the client can resume
- `GET /files/{file_id}` → metadata + CDN URLs for the file and thumbnails

### Data model
`files`: `file_id` (PK), `owner_id`, `name`, `size`, `content_type`, `status` (pending / uploaded / failed), `thumbnail_status` (pending / ready / failed), `s3_key`, `created_at`. Bytes live in S3, never in the database or the queue.

### High-level design

```mermaid
flowchart LR
  C[Client] -->|1 init upload| API[Upload API<br/>behind LB]
  API -->|file_id, presigned part URLs| C
  C -->|2 PUT parts directly| S3[(Object store<br/>S3, multipart)]
  C -->|3 complete| API
  API -->|status = uploaded| MD[(Metadata DB<br/>PK = file_id)]
  S3 -->|ObjectCreated event| Q[[Queue]]
  Q --> TW[Thumbnail workers<br/>autoscaled]
  TW -->|read original| S3
  TW -->|write thumbnails| S3
  TW -->|thumbnail_status = ready| MD
  C -->|4 GET file / thumbnail| CDN[CDN]
  CDN -->|cache miss| S3
  C -->|metadata| API
  API -->|cache-aside| RC[(Redis)]
  RC --> MD
```

**Write path:** the client asks the API to start an upload, gets presigned part URLs, uploads parts straight to S3 (the API never touches the bytes), then calls complete. S3 emits an event; a worker makes thumbnails and marks them ready.

**Read path:** metadata comes from the API (Redis, then the DB); file and thumbnail bytes come from the CDN, which falls back to S3.

### Key flow

```mermaid
sequenceDiagram
  participant C as Client
  participant A as Upload API
  participant S as S3
  participant M as Metadata DB
  participant Q as Queue
  participant W as Thumbnail worker
  C->>A: POST /uploads {name, size, type}
  A->>M: insert file_id, status = pending
  A->>S: create multipart upload
  A-->>C: file_id + presigned URLs per 10 MB part
  loop each part (retry or resume failed parts only)
    C->>S: PUT part n
  end
  C->>A: POST /uploads/{file_id}/complete {part ETags}
  A->>S: complete multipart upload
  A->>M: status = uploaded
  S->>Q: ObjectCreated event
  Q->>W: job(file_id)
  W->>S: read original, write 3 thumbnail sizes
  W->>M: thumbnail_status = ready
```

### Deep dives
- **Presigned multipart upload.** Large files go straight to S3 in parts, so app servers stay small and stateless and a dropped connection only re-sends the missing parts.
- **Async thumbnails.** The queue carries only `file_id`, never file bytes. Workers are idempotent (same input, same output key), so retries are safe; failures go to a dead-letter queue.
- **CDN read path.** Thumbnails and popular files are cached at the edge; S3 is the origin.
- **Abandoned uploads.** An S3 lifecycle rule aborts incomplete multipart uploads after a day.
- **Consistency.** The client polls `thumbnail_status` or gets a push when ready; until then it shows a placeholder.

### Scaling, failure and monitoring
- **10×:** S3 and the CDN scale on their own; autoscale workers on queue depth; shard metadata by `file_id`.
- **Failures:** worker crash → message reappears after the visibility timeout; S3 durability covers disk loss.
- **Monitor:** upload success rate, part retry rate, queue depth and age, thumbnail p99 latency, CDN hit rate, abandoned uploads.

## Points a strong answer also covers
- Use average file size for storage and bandwidth, and multiply reads by the read:write ratio.
- Keep file bytes out of the API servers, database and queue.
- Add a resume endpoint and a thumbnail status field to the API.
- Label every arrow with what flows along it.
