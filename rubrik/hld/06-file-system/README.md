# Rubrik HLD · Design and implement a Linux file system

**Reported:** New grad, September 2025 ("Design and Implement a Linux File System"). It overlaps with the System Coding rounds, which the recruiter says cover file systems, so expect "now implement part of it" and "make it thread-safe".

**Number to memorize:** **4 KB blocks with 4-byte pointers → 1,024 pointers per block**, so the largest file is about **4 TB** (12 direct + single + double + triple indirect).

**Runnable code:** [mini_fs.cpp](mini_fs.cpp), a small working version of the design below (inodes, bitmaps, directories, path lookup) on a simulated disk, with tests.

## Model solution

### Clarifying questions
| Question | Assumption for this answer |
|---|---|
| A local disk file system (like ext4) or a distributed one? | Local, single disk |
| Which operations? | `create`, `open`, `read`, `write`, `unlink`, `mkdir`, `ls`, `rename` |
| Must it survive a power cut mid-write? | Yes: metadata must stay consistent (journaling) |
| How many processes at once? | Many, so concurrent access must be safe |
| Disk size? | 1 TB, 4 KB blocks |

### Requirements
- **Functional:** a tree of directories and files; read and write anywhere in a file; create, delete, rename; list a directory.
- **Non-functional:** consistent after a crash; fast for small files and large sequential reads; safe under concurrent access; wastes little space.

### Estimations
| Quantity | Working | Result |
|---|---|---|
| Blocks | 1 TB ÷ 4 KB = 10¹² ÷ 4 × 10³ | **2.5 × 10⁸ blocks** |
| Block bitmap | 2.5 × 10⁸ bits ÷ 8 | **~30 MB**: small enough to cache in memory |
| Inodes | one per 16 KB of disk: 10¹² ÷ 1.6 × 10⁴ | ~6 × 10⁷ inodes |
| Inode table | 6 × 10⁷ × 256 B | **~16 GB** (1.6% of the disk) |
| Pointers per block | 4 KB ÷ 4 B | **1,024** |
| Largest file | 12 × 4 KB + 1,024 × 4 KB + 1,024² × 4 KB + 1,024³ × 4 KB | 48 KB + 4 MB + 4 GB + **~4 TB** |

### Interface (system calls)
- `int open(path, flags)` → file descriptor · `close(fd)`
- `ssize_t read(fd, buf, n)` · `ssize_t write(fd, buf, n)` · `lseek(fd, offset, whence)`
- `mkdir(path)` · `unlink(path)` · `rename(old, new)` · `readdir(path)` · `stat(path)` · `fsync(fd)`

### Design

![On-disk layout](layout.png)

*Source: [layout.mermaid](layout.mermaid)*

**The pieces**
1. **Superblock:** block size, counts, and where each region starts. Read first at mount.
2. **Inode and block bitmaps:** one bit per inode or block, so finding free space is a bit scan.
3. **Inode table:** each file's metadata (type, size, owner, permissions, timestamps, link count) and pointers to its data blocks. 12 direct pointers cover small files cheaply; single, double and triple indirect blocks cover huge ones.
4. **Directories are files** whose data is a list of `(name → inode number)` entries. The file name lives in the directory, not the inode, which is why one file can have several names (hard links).
5. **Data blocks** hold file contents and directory entries.

**Path lookup** for `/docs/a.txt`: start at the root inode (a fixed number, e.g. 2) → read its entries → find `docs` → inode 12 → read its entries → find `a.txt` → inode 57. Cache recent lookups (the dentry cache) so this doesn't hit the disk every time.

**Writing 10 KB to a new file:** find a free inode in the inode bitmap → fill it in → add `(name → inode)` to the parent directory → find three free blocks in the block bitmap → write the data → store the block pointers in the inode → update the size.

### Deep dives
- **Crash consistency.** One write touches several blocks: the bitmap, the inode, the directory and the data. A crash in the middle leaves them disagreeing, for example a block marked used that no inode points to. **Journaling** fixes this: first write all the metadata changes to the journal, then a commit record, then apply them in place, then free the journal entry. After a crash, replay committed transactions and ignore uncommitted ones. ext4's default mode journals only metadata, writing data blocks first so an inode never points at garbage.
- **Page cache and fsync.** Writes go to memory and reach the disk later, so `write` returning doesn't mean the data is safe. `fsync` forces it to disk. That's why safe file replacement is "write a temp file, fsync, rename": rename is atomic in a directory.
- **Allocation and fragmentation.** Allocate a file's blocks close together to keep reads sequential. **Extents** ("blocks 1,000 to 1,999") replace a long list of single pointers for big files, which is what ext4 does.
- **Concurrency.** A lock per inode (reader–writer: many readers or one writer) lets different files proceed in parallel. Operations touching two directories, like `rename`, take both locks **in inode-number order** to avoid deadlock. Bitmap allocation needs its own lock or per-region locks. [mini_fs.cpp](mini_fs.cpp) uses one global mutex, which is correct but serializes everything; say that's the starting point.
- **Delete while open.** `unlink` removes the name; the inode and blocks are freed only when the link count and the number of open handles both reach zero.
- **The Rubrik angle.** Backups read the whole file system: snapshots (copy-on-write, so the backup sees one consistent moment), and change tracking (which blocks changed since the last backup) let incremental backups read only what changed.

## Points a strong answer also covers
- Draw the disk layout first, then walk one path lookup and one write through it.
- Do the pointer arithmetic for the largest file out loud.
- Bring up crash consistency before being asked, and explain journaling in four steps.
- For the implementation part, start with a single lock and explain how you'd move to per-inode locks with lock ordering.
