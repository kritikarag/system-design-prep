// Synchronising two huge in-memory hash maps across continents (Rubrik round:
// "Multithreading / Distributed Systems").
//
// Two nodes, USA and Europe, each hold a ~32 GB hash map: key -> (data, version).
// Make them identical. At most 5% of entries differ. Rules:
//   1. Different versions -> the higher version wins.
//   2. Same version, different data -> the USA copy wins.
//   3. Every key exists on both nodes.
// Network transfer is very expensive; local CPU is very cheap. Minimise bytes sent.
//
// KEY LEARNING POINTS
//  - Never send data to FIND differences. Send small fingerprints (hashes), find the few keys that
//    differ, then send real data only for those.
//  - You don't need to send keys either: both nodes sort their keys the same way (by a hash of the
//    key), so "position i" means the same key on both sides. Fingerprints are sent in that order.
//  - Compare in small buckets first. One 8-byte hash per bucket of B keys; only buckets whose hashes
//    differ get expanded into per-key fingerprints.
//  - THE TRAP: big buckets (or a Merkle tree over millions of keys) sound clever but with 5% of keys
//    differing, nearly every big bucket contains a difference, so you expand everything anyway.
//    The best bucket size here is about 4-6 keys. Solution 2 measures this.
//  - The conflict rules collapse to one comparison: if usaVersion >= euVersion the USA copy wins,
//    otherwise Europe's does. Each differing value crosses the network once, in one direction.
//  - Multithreading: split the sorted key range into chunks, one per thread. Each thread hashes and
//    compares only its own chunk, so no locks are needed.
//
// The simulation uses 60,000 keys instead of 300 million so it runs in seconds, and counts every
// byte that would cross the network.
#include <iostream>
#include <thread>
#include <atomic>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <random>
#include <cstdint>
#include <cassert>
using namespace std;

// =====================================================================================
// SOLUTION 1 — beginner-friendly. Read this first.
// Plain class, while(...) cv.wait(lock), simple names. This is what to write in an interview.
// =====================================================================================

// NEW IN THIS FILE (explained in BASICS.md):
//  - uint64_t: an unsigned 64-bit integer, the usual type for hashes (needs <cstdint>)
//  - a custom sort order: sort(begin, end, compareFunction) — BASICS §10
//  - .at(key) on an unordered_map: like [key], but never inserts (and is safe to call from several
//    threads at once, which Solution 2 relies on)
//  - no locks at all in Solution 1: it is single-threaded on purpose, to show the protocol clearly

namespace advanced { void run(); }

struct Entry {
    string data;
    int version;
};

// FNV-1a: a simple, fast hash that gives the SAME answer on every machine (std::hash doesn't
// promise that, and both nodes must agree on every hash).
uint64_t fnv1a(const string& text) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : text) {
        h = h ^ c;
        h = h * 1099511628211ULL;
    }
    return h;
}

// Sort keys by the hash of the key (ties broken by the key itself). Both nodes use this, and since
// they hold the same keys, both end up with the same order without exchanging a single key.
bool byKeyHash(const string& a, const string& b) {
    uint64_t ha = fnv1a(a), hb = fnv1a(b);
    if (ha != hb) return ha < hb;
    return a < b;
}

class Node {
public:
    string name;
    unordered_map<string, Entry> table;
    vector<string> order;               // keys in the agreed order; position i = same key on both nodes

    void buildOrder() {
        order.clear();
        for (auto& kv : table) order.push_back(kv.first);
        sort(order.begin(), order.end(), byKeyHash);
    }

    // Fingerprint of ONE entry: changes if the version or the data changes.
    uint64_t keyFingerprint(int position) {
        const string& key = order[position];
        const Entry& e = table.at(key);
        return fnv1a(key + "|" + to_string(e.version) + "|" + e.data);
    }

    // Fingerprint of a whole bucket: positions [bucket*B, bucket*B + B).
    uint64_t bucketHash(int bucket, int B) {
        uint64_t h = 1469598103934665603ULL;
        int start = bucket * B;
        int end = min(start + B, (int)order.size());
        for (int p = start; p < end; p++) {
            h = (h ^ keyFingerprint(p)) * 1099511628211ULL;   // mix in each entry, in order
        }
        return h;
    }
};

// Everything that "crosses the ocean" is counted here.
struct Network {
    long long bytes = 0;
    void send(long long n) { bytes += n; }
};

struct SyncResult {
    long long bytesSent;
    int differingKeys;
    int usaToEurope;
    int europeToUsa;
};

SyncResult syncMaps(Node& usa, Node& europe, int B) {
    Network net;
    int n = usa.order.size();
    int buckets = (n + B - 1) / B;

    // Step 1: USA sends one 8-byte hash per bucket.
    vector<uint64_t> usaBucketHashes(buckets);
    for (int b = 0; b < buckets; b++) usaBucketHashes[b] = usa.bucketHash(b, B);
    net.send(8LL * buckets);

    // Step 2: Europe compares with its own bucket hashes and sends back the dirty bucket numbers.
    vector<int> dirtyBuckets;
    for (int b = 0; b < buckets; b++) {
        if (europe.bucketHash(b, B) != usaBucketHashes[b]) dirtyBuckets.push_back(b);
    }
    net.send(4LL * dirtyBuckets.size());

    // Step 3: for dirty buckets only, USA sends per-key fingerprints. Europe finds the exact keys.
    vector<int> differingPositions;
    for (int b : dirtyBuckets) {
        int start = b * B;
        int end = min(start + B, n);
        for (int p = start; p < end; p++) {
            net.send(8);
            if (usa.keyFingerprint(p) != europe.keyFingerprint(p)) differingPositions.push_back(p);
        }
    }

    // Step 4: Europe sends (position, its version) for each differing key: 4 + 4 bytes.
    net.send(8LL * differingPositions.size());

    // Step 5: USA applies the rules. usaVersion >= euVersion covers BOTH "USA is newer" and
    // "same version, USA is the source of truth". Otherwise Europe's copy is newer.
    int toEurope = 0, toUsa = 0;
    for (int p : differingPositions) {
        const string& key = usa.order[p];
        assert(europe.order[p] == key);          // (simulation check only: the orders really match)
        Entry& u = usa.table.at(key);
        Entry& e = europe.table.at(key);
        if (u.version >= e.version) {
            e = u;                               // USA -> Europe: position + version + data
            net.send(4 + 4 + u.data.size());
            toEurope++;
        } else {
            net.send(4);                         // USA asks Europe for this position...
            u = e;                               // ...Europe -> USA: version + data
            net.send(4 + e.data.size());
            toUsa++;
        }
    }
    return {net.bytes, (int)differingPositions.size(), toEurope, toUsa};
}

// ---------- test ----------
// Build two maps that are identical except for ~5% of keys, and work out the correct final
// value of every key using the rules, so we can check the sync got every one right.
const int NUM_KEYS = 60000;

void buildTestMaps(Node& usa, Node& europe, unordered_map<string, Entry>& expected) {
    mt19937 rng(42);
    usa.table.clear(); europe.table.clear(); expected.clear();
    for (int i = 0; i < NUM_KEYS; i++) {
        string key = "user:" + to_string(i);
        string data(20 + rng() % 41, 'a' + rng() % 26);        // a value of 20-60 characters
        int version = 1 + rng() % 10;
        Entry e{data, version};
        usa.table[key] = e;
        europe.table[key] = e;
        if (rng() % 20 == 0) {                                  // ~5% of keys get a discrepancy
            int kind = rng() % 5;
            if (kind <= 1) {                                    // USA newer
                usa.table[key] = {data + "-us", version + 1};
            } else if (kind <= 3) {                             // Europe newer
                europe.table[key] = {data + "-eu", version + 2};
            } else {                                            // same version, different data
                europe.table[key] = {data + "-eu-conflict", version};
            }
        }
        const Entry& u = usa.table[key];
        const Entry& eu = europe.table[key];
        expected[key] = (u.version >= eu.version) ? u : eu;
    }
    usa.buildOrder();
    europe.buildOrder();
}

bool matchesExpected(Node& node, unordered_map<string, Entry>& expected) {
    for (auto& kv : expected) {
        const Entry& e = node.table.at(kv.first);
        if (e.version != kv.second.version || e.data != kv.second.data) return false;
    }
    return true;
}

long long fullCopyBytes(Node& node) {               // what "just send everything" would cost
    long long total = 0;
    for (auto& kv : node.table) total += kv.first.size() + kv.second.data.size() + 4;
    return total;
}

int main() {
    Node usa, europe;
    usa.name = "USA"; europe.name = "Europe";
    unordered_map<string, Entry> expected;
    buildTestMaps(usa, europe, expected);
    long long naive = fullCopyBytes(usa);

    SyncResult r = syncMaps(usa, europe, 5);
    assert(matchesExpected(usa, expected) && matchesExpected(europe, expected));

    cout << "Keys: " << NUM_KEYS << ", differing: " << r.differingKeys
         << " (USA->EU " << r.usaToEurope << ", EU->USA " << r.europeToUsa << ")\n";
    cout << "Sending the whole map: " << naive / 1024 << " KB\n";
    cout << "Fingerprint protocol:  " << r.bytesSent / 1024 << " KB ("
         << (100 * r.bytesSent / naive) << "% of a full copy)\n";

    SyncResult again = syncMaps(usa, europe, 5);     // already in sync: only bucket hashes travel
    assert(again.differingKeys == 0);
    cout << "Second sync of identical maps: " << again.bytesSent / 1024 << " KB\nSolution 1 OK\n";
    advanced::run();
}

// =====================================================================================
// SOLUTION 2 — advanced. Same ideas with more idiomatic C++ (RAII helpers, lambdas,
// templates, std::optional) plus extra variants and follow-ups. Read after Solution 1.
// =====================================================================================

// NEW IN THIS FILE (explained in BASICS.md):
//  - the same protocol run by several threads, each owning a slice of positions — no locks needed
//  - atomic<long long> byte counter shared by all threads — BASICS §6
//  - a sweep over bucket sizes, to MEASURE the trade-off instead of guessing
//  - why concurrent .at()/.find() on one unordered_map is safe while operator[] is not

namespace advanced {

// Runs fn(threadIndex, start, end) on T threads, each getting a contiguous slice of [0, n).
template <typename F>
void parallelFor(int n, int T, F fn) {
    std::vector<std::thread> ts;
    for (int t = 0; t < T; ++t) {
        int start = (long long)n * t / T, end = (long long)n * (t + 1) / T;
        ts.emplace_back(fn, t, start, end);
    }
    for (auto& t : ts) t.join();
}

SyncResult parallelSync(Node& usa, Node& europe, int B, int T) {
    std::atomic<long long> bytes{0};
    const int n = (int)usa.order.size();
    const int buckets = (n + B - 1) / B;

    // Steps 1-2: each thread hashes its own range of buckets on both nodes. Each thread writes
    // only its own slice of `dirty`, so the threads never touch the same memory.
    std::vector<char> dirty(buckets, 0);
    parallelFor(buckets, T, [&](int, int start, int end) {
        for (int b = start; b < end; ++b)
            dirty[b] = usa.bucketHash(b, B) != europe.bucketHash(b, B);
    });
    long long dirtyCount = std::count(dirty.begin(), dirty.end(), 1);
    bytes += 8LL * buckets + 4LL * dirtyCount;

    // Step 3: expand dirty buckets into per-key comparisons, again split by bucket range.
    // Each thread collects its findings in its own vector; we merge after join().
    std::vector<std::vector<int>> found(T);
    parallelFor(buckets, T, [&](int t, int start, int end) {
        long long local = 0;
        for (int b = start; b < end; ++b) {
            if (!dirty[b]) continue;
            for (int p = b * B; p < std::min(b * B + B, n); ++p) {
                local += 8;
                if (usa.keyFingerprint(p) != europe.keyFingerprint(p)) found[t].push_back(p);
            }
        }
        bytes += local;                                  // one atomic add per thread, not per key
    });
    std::vector<int> diff;
    for (auto& v : found) diff.insert(diff.end(), v.begin(), v.end());
    bytes += 8LL * diff.size();

    // Step 5: apply. Different threads update DIFFERENT keys. That's safe because .at() only looks
    // up an existing element (the standard treats find/at as read-only for data-race purposes) and
    // we only write that element's value. operator[] would be unsafe: it may insert and rehash.
    std::atomic<int> toEu{0}, toUs{0};
    parallelFor((int)diff.size(), T, [&](int, int start, int end) {
        long long local = 0;
        for (int i = start; i < end; ++i) {
            const std::string& key = usa.order[diff[i]];
            Entry& u = usa.table.at(key);
            Entry& e = europe.table.at(key);
            if (u.version >= e.version) { e = u; local += 8 + u.data.size(); ++toEu; }
            else                        { u = e; local += 8 + e.data.size(); ++toUs; }
        }
        bytes += local;
    });
    return {bytes.load(), (int)diff.size(), toEu.load(), toUs.load()};
}

void run() {
    Node baseUsa, baseEurope;
    std::unordered_map<std::string, Entry> expected;
    buildTestMaps(baseUsa, baseEurope, expected);        // build the test data once...

    std::cout << "\nBucket size sweep (bytes crossing the network, per key):\n";
    long long best = -1; int bestB = 0;
    for (int B : {1, 2, 4, 5, 6, 8, 16, 64, 1024, 65536}) {
        Node usa = baseUsa, europe = baseEurope;         // ...and give each run a fresh copy
        SyncResult r = parallelSync(usa, europe, B, 4);
        assert(matchesExpected(usa, expected) && matchesExpected(europe, expected));
        double perKey = (double)r.bytesSent / NUM_KEYS;
        std::printf("  B = %-6d %6.2f bytes/key%s\n", B, perKey,
                    B >= 1024 ? "   <- big buckets: almost all dirty, like a Merkle tree here" : "");
        if (best < 0 || r.bytesSent < best) { best = r.bytesSent; bestB = B; }
    }
    std::cout << "Cheapest bucket size: " << bestB << "\n";
    assert(bestB >= 2 && bestB <= 16);
    std::cout << "Solution 2 OK\n";
}
}  // namespace advanced

// Interview follow-ups worth raising yourself:
//  - Fingerprint size: 64 bits makes an accidental match ~1 in 10^19 per comparison. 32 bits is NOT
//    safe at 300 million keys: you'd very likely miss a real difference somewhere.
//  - When discrepancies are RARE (say 0.01%), big buckets / a Merkle tree win: whole subtrees match
//    and are skipped. The right structure depends on the discrepancy rate. That's the real insight.
//  - Live writes during sync: snapshot first, or sync up to a version watermark and catch up later.
//  - Large values that differ slightly: send a binary diff (rsync-style), not the whole value.
//  - Order-independent bucket hashes (sum of entry hashes) let you avoid sorting, at the cost of
//    bucketing by hash(key) % numBuckets, where bucket sizes then vary.
//  - Chunk the transfer so a network failure only resends one chunk, and make applying idempotent.
