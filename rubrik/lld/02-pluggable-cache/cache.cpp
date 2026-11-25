// Pluggable cache: swappable eviction policy, thread-safe without one global lock.
// Build: g++ -std=c++17 -Wall -pthread cache.cpp -o cache && ./cache
//
// Patterns used, and why:
//  - Strategy (EvictionPolicy) : LRU, LFU and FIFO are interchangeable; the cache never changes.
//  - Factory  (makePolicy)     : turns a policy name from config into the right class.
//  - Builder  (CacheBuilder)   : the cache has several optional settings; a builder keeps
//                                construction readable and validates the combination.
// Thread safety: the cache is split into SHARDS, each with its own mutex and its own policy, so
// threads touching different keys rarely wait for each other.
#include <iostream>
#include <string>
#include <list>
#include <map>
#include <unordered_map>
#include <vector>
#include <memory>
#include <mutex>
#include <thread>
#include <functional>
#include <stdexcept>
#include <cassert>
using namespace std;

using Key = string;
using Value = string;

// ---------- Strategy: decides WHICH key to evict ----------
class EvictionPolicy {
public:
    virtual ~EvictionPolicy() {}
    virtual void inserted(const Key& k) = 0;
    virtual void accessed(const Key& k) = 0;
    virtual void removed(const Key& k) = 0;
    virtual Key victim() = 0;                 // only called when the cache is full, so never empty
};

// Least recently used: a list ordered by last use + a map to find each key's node in O(1).
class LRUPolicy : public EvictionPolicy {
    list<Key> order;                          // front = most recently used
    unordered_map<Key, list<Key>::iterator> where;
public:
    void inserted(const Key& k) override { order.push_front(k); where[k] = order.begin(); }
    void accessed(const Key& k) override { order.splice(order.begin(), order, where[k]); }
    void removed(const Key& k) override  { order.erase(where[k]); where.erase(k); }
    Key victim() override                { return order.back(); }
};

// First in, first out: like LRU, but a read does NOT move the key.
class FIFOPolicy : public EvictionPolicy {
    list<Key> order;
    unordered_map<Key, list<Key>::iterator> where;
public:
    void inserted(const Key& k) override { order.push_front(k); where[k] = order.begin(); }
    void accessed(const Key&) override   {}
    void removed(const Key& k) override  { order.erase(where[k]); where.erase(k); }
    Key victim() override                { return order.back(); }
};

// Least frequently used, O(1): keys grouped in lists by use count; ties broken by recency.
class LFUPolicy : public EvictionPolicy {
    unordered_map<Key, int> freq;
    map<int, list<Key>> byFreq;               // use count -> keys, front = most recent
    unordered_map<Key, list<Key>::iterator> where;
    void moveTo(const Key& k, int f) {
        byFreq[f].push_front(k);
        where[k] = byFreq[f].begin();
        freq[k] = f;
    }
    void detach(const Key& k) {
        int f = freq[k];
        byFreq[f].erase(where[k]);
        if (byFreq[f].empty()) byFreq.erase(f);
    }
public:
    void inserted(const Key& k) override { moveTo(k, 1); }
    void accessed(const Key& k) override { int f = freq[k]; detach(k); moveTo(k, f + 1); }
    void removed(const Key& k) override  { detach(k); freq.erase(k); where.erase(k); }
    Key victim() override                { return byFreq.begin()->second.back(); }   // lowest count, oldest
};

// ---------- Factory ----------
unique_ptr<EvictionPolicy> makePolicy(const string& name) {
    if (name == "lru")  return make_unique<LRUPolicy>();
    if (name == "lfu")  return make_unique<LFUPolicy>();
    if (name == "fifo") return make_unique<FIFOPolicy>();
    throw invalid_argument("unknown policy " + name);
}

// ---------- One shard: a small, single-lock cache ----------
class CacheShard {
    mutex m;
    size_t capacity;
    unordered_map<Key, Value> data;
    unique_ptr<EvictionPolicy> policy;
public:
    int evictions = 0;                        // read only after all threads finish
    CacheShard(size_t capacity, unique_ptr<EvictionPolicy> policy) : capacity(capacity), policy(move(policy)) {}

    bool get(const Key& k, Value& out) {
        lock_guard<mutex> lock(m);            // even a read changes the policy's order, so it needs the lock
        auto it = data.find(k);
        if (it == data.end()) return false;
        policy->accessed(k);
        out = it->second;
        return true;
    }
    void put(const Key& k, const Value& v) {
        lock_guard<mutex> lock(m);
        auto it = data.find(k);
        if (it != data.end()) { it->second = v; policy->accessed(k); return; }
        if (data.size() == capacity) {
            Key old = policy->victim();
            policy->removed(old);
            data.erase(old);
            evictions++;
        }
        data[k] = v;
        policy->inserted(k);
    }
    bool remove(const Key& k) {
        lock_guard<mutex> lock(m);
        if (!data.erase(k)) return false;
        policy->removed(k);
        return true;
    }
    size_t size() { lock_guard<mutex> lock(m); return data.size(); }
};

// ---------- The cache callers use: routes each key to a shard ----------
class Cache {
    vector<unique_ptr<CacheShard>> shards;
    CacheShard& shardFor(const Key& k) { return *shards[hash<Key>{}(k) % shards.size()]; }
public:
    Cache(size_t capacity, size_t numShards, const string& policyName) {
        size_t perShard = (capacity + numShards - 1) / numShards;
        for (size_t i = 0; i < numShards; i++)
            shards.push_back(make_unique<CacheShard>(perShard, makePolicy(policyName)));
    }
    bool get(const Key& k, Value& out)     { return shardFor(k).get(k, out); }
    void put(const Key& k, const Value& v) { shardFor(k).put(k, v); }
    bool remove(const Key& k)              { return shardFor(k).remove(k); }
    size_t size() { size_t n = 0; for (auto& s : shards) n += s->size(); return n; }
};

// ---------- Builder ----------
class CacheBuilder {
    size_t capacity = 1000, shards = 16;
    string policy = "lru";
public:
    CacheBuilder& withCapacity(size_t c)       { capacity = c; return *this; }
    CacheBuilder& withShards(size_t s)         { shards = s; return *this; }
    CacheBuilder& withPolicy(const string& p)  { policy = p; return *this; }
    unique_ptr<Cache> build() {
        if (capacity == 0 || shards == 0 || shards > capacity) throw invalid_argument("bad cache settings");
        return make_unique<Cache>(capacity, shards, policy);
    }
};

// ---------- tests ----------
bool has(Cache& c, const Key& k) { Value v; return c.get(k, v); }

void worker(Cache* c, int id) {
    for (int i = 0; i < 20000; i++) {
        Key k = "k" + to_string((i * 7 + id) % 500);
        Value v;
        if (c->get(k, v)) assert(v == "v" + k);
        else c->put(k, "v" + k);
    }
}

int main() {
    // One shard, capacity 2, so eviction order is easy to see.
    auto lru = CacheBuilder().withCapacity(2).withShards(1).withPolicy("lru").build();
    lru->put("a", "1"); lru->put("b", "2");
    assert(has(*lru, "a"));                    // a is now more recent than b
    lru->put("c", "3");                        // evicts b
    assert(has(*lru, "a") && !has(*lru, "b") && has(*lru, "c"));

    auto fifo = CacheBuilder().withCapacity(2).withShards(1).withPolicy("fifo").build();
    fifo->put("a", "1"); fifo->put("b", "2");
    assert(has(*fifo, "a"));                   // reading doesn't matter for FIFO
    fifo->put("c", "3");                       // evicts a, the oldest insert
    assert(!has(*fifo, "a") && has(*fifo, "b"));

    auto lfu = CacheBuilder().withCapacity(2).withShards(1).withPolicy("lfu").build();
    lfu->put("a", "1"); lfu->put("b", "2");
    has(*lfu, "a"); has(*lfu, "a"); has(*lfu, "b");   // a used 3 times, b twice
    lfu->put("c", "3");                        // evicts b, the least used
    assert(has(*lfu, "a") && !has(*lfu, "b") && has(*lfu, "c"));

    bool threw = false;
    try { CacheBuilder().withPolicy("random").build(); } catch (const invalid_argument&) { threw = true; }
    assert(threw);

    // Many threads on a sharded cache.
    auto shared = CacheBuilder().withCapacity(200).withShards(8).withPolicy("lru").build();
    vector<thread> ts;
    for (int i = 0; i < 8; i++) ts.emplace_back(worker, shared.get(), i);
    for (auto& t : ts) t.join();
    assert(shared->size() <= 200);
    cout << "cache OK\n";
}
