// Logical memory unit: low-level design in C++ (see README.md).
// Build: g++ -std=c++17 -Wall -pthread memory_unit.cpp -o mmu && ./mmu
//
// The reported question: "A CPU requests a page by pageId. If the page is in logical memory,
// return it; otherwise fetch it from physical memory. Maintain all entries of a page, and return
// the most recent entry or the k most recent entries." Then: "make it thread-safe".
//
// Patterns used, and why:
//  - Strategy (ReplacementPolicy) : LRU, FIFO and CLOCK are interchangeable eviction rules.
//  - Dependency injection (Backing store) : the slow memory is an interface, so tests use a fake.
#include <iostream>
#include <string>
#include <vector>
#include <list>
#include <unordered_map>
#include <memory>
#include <mutex>
#include <thread>
#include <atomic>
#include <cassert>
using namespace std;

// ---------- the slow "physical memory" ----------
class BackingStore {
public:
    virtual ~BackingStore() {}
    virtual vector<string> load(int pageId) = 0;                     // all entries of a page
    virtual void save(int pageId, const vector<string>& entries) = 0;
};

class FakeDisk : public BackingStore {
    mutex m;
    unordered_map<int, vector<string>> pages;
public:
    atomic<int> loads{0}, saves{0};
    vector<string> load(int pageId) override {
        loads++;
        lock_guard<mutex> l(m);
        return pages[pageId];                                         // a new page starts empty
    }
    void save(int pageId, const vector<string>& entries) override {
        saves++;
        lock_guard<mutex> l(m);
        pages[pageId] = entries;
    }
    vector<string> peek(int pageId) { lock_guard<mutex> l(m); return pages[pageId]; }
};

// ---------- Strategy: which resident page to evict ----------
class ReplacementPolicy {
public:
    virtual ~ReplacementPolicy() {}
    virtual void added(int page) = 0;
    virtual void used(int page) = 0;
    virtual void removed(int page) = 0;
    virtual int victim() = 0;
};

class LRU : public ReplacementPolicy {
    list<int> order;                                                  // front = most recent
    unordered_map<int, list<int>::iterator> where;
public:
    void added(int p) override   { order.push_front(p); where[p] = order.begin(); }
    void used(int p) override    { order.splice(order.begin(), order, where[p]); }
    void removed(int p) override { order.erase(where[p]); where.erase(p); }
    int victim() override        { return order.back(); }
};

class FIFO : public ReplacementPolicy {
    list<int> order;
    unordered_map<int, list<int>::iterator> where;
public:
    void added(int p) override   { order.push_front(p); where[p] = order.begin(); }
    void used(int) override      {}
    void removed(int p) override { order.erase(where[p]); where.erase(p); }
    int victim() override        { return order.back(); }
};

// CLOCK (second chance): what real OS kernels use. Each page has a "recently used" bit; the hand
// sweeps round, clearing bits, and evicts the first page whose bit is already clear.
class Clock : public ReplacementPolicy {
    vector<int> ring;
    unordered_map<int, bool> referenced;
    size_t hand = 0;
public:
    void added(int p) override   { ring.push_back(p); referenced[p] = true; }
    void used(int p) override    { referenced[p] = true; }
    void removed(int p) override {
        for (size_t i = 0; i < ring.size(); i++)
            if (ring[i] == p) { ring.erase(ring.begin() + i); if (hand > i) hand--; break; }
        referenced.erase(p);
        if (hand >= ring.size()) hand = 0;
    }
    int victim() override {
        while (true) {
            int p = ring[hand];
            if (!referenced[p]) return p;
            referenced[p] = false;                                    // second chance
            hand = (hand + 1) % ring.size();
        }
    }
};

// ---------- the memory unit ----------
class MemoryUnit {
    struct Frame {
        vector<string> entries;                                       // oldest first
        bool dirty = false;
    };
    mutex m;
    size_t capacity;
    BackingStore& store;
    unique_ptr<ReplacementPolicy> policy;
    unordered_map<int, Frame> frames;                                 // the page table: pageId -> frame

    // Make sure the page is in memory; returns its frame. Called with the lock held.
    Frame& residentPage(int pageId) {
        auto it = frames.find(pageId);
        if (it != frames.end()) { hits++; policy->used(pageId); return it->second; }
        misses++;                                                     // page fault
        if (frames.size() == capacity) {
            int v = policy->victim();
            if (frames[v].dirty) store.save(v, frames[v].entries);   // write back before reuse
            policy->removed(v);
            frames.erase(v);
        }
        Frame& f = frames[pageId];
        f.entries = store.load(pageId);
        policy->added(pageId);
        return f;
    }

public:
    int hits = 0, misses = 0;                                         // read after threads finish

    MemoryUnit(size_t capacity, BackingStore& store, unique_ptr<ReplacementPolicy> policy)
        : capacity(capacity), store(store), policy(move(policy)) {}

    void write(int pageId, const string& value) {
        lock_guard<mutex> l(m);
        Frame& f = residentPage(pageId);
        f.entries.push_back(value);
        f.dirty = true;
    }
    // Most recent entry, or "" if the page has none.
    string read(int pageId) {
        lock_guard<mutex> l(m);
        Frame& f = residentPage(pageId);
        return f.entries.empty() ? "" : f.entries.back();
    }
    // The k most recent entries, newest first.
    vector<string> latest(int pageId, size_t k) {
        lock_guard<mutex> l(m);
        Frame& f = residentPage(pageId);
        vector<string> out;
        for (size_t i = 0; i < k && i < f.entries.size(); i++) out.push_back(f.entries[f.entries.size() - 1 - i]);
        return out;
    }
    void flush() {                                                    // write every dirty page back
        lock_guard<mutex> l(m);
        for (auto& [id, f] : frames) if (f.dirty) { store.save(id, f.entries); f.dirty = false; }
    }
    bool isResident(int pageId) { lock_guard<mutex> l(m); return frames.count(pageId) > 0; }
};

// Access pattern 1,2,3,1,4 with 3 frames: LRU evicts 2 (least recently used), FIFO evicts 1 (oldest).
void checkPolicy(unique_ptr<ReplacementPolicy> p, int expectedEvicted, int expectedKept) {
    FakeDisk disk;
    MemoryUnit mu(3, disk, move(p));
    for (int page : {1, 2, 3, 1, 4}) mu.read(page);
    assert(!mu.isResident(expectedEvicted) && mu.isResident(expectedKept));
}

int main() {
    FakeDisk disk;
    MemoryUnit mu(2, disk, make_unique<LRU>());
    mu.write(7, "a"); mu.write(7, "b"); mu.write(7, "c");
    assert(mu.read(7) == "c");
    assert((mu.latest(7, 2) == vector<string>{"c", "b"}));
    assert((mu.latest(7, 10) == vector<string>{"c", "b", "a"}));

    mu.write(8, "x");
    mu.read(9);                                       // evicts 7 (least recent), which is dirty
    assert(disk.saves == 1 && (disk.peek(7) == vector<string>{"a", "b", "c"}));
    assert(mu.read(7) == "c");                        // page fault: loads it back with its history

    checkPolicy(make_unique<LRU>(), 2, 1);
    checkPolicy(make_unique<FIFO>(), 1, 2);
    checkPolicy(make_unique<Clock>(), 1, 2);          // all bits set, so the hand clears them and evicts 1

    // Many threads.
    FakeDisk d2;
    MemoryUnit shared(4, d2, make_unique<LRU>());
    vector<thread> ts;
    for (int t = 0; t < 6; t++) ts.emplace_back([&shared, t] {
        for (int i = 0; i < 300; i++) shared.write(t, to_string(i));     // each thread owns one page
    });
    for (auto& t : ts) t.join();
    shared.flush();
    for (int t = 0; t < 6; t++) assert(d2.peek(t).size() == 300 && d2.peek(t).back() == "299");
    cout << "memory_unit OK (hits " << shared.hits << ", page faults " << shared.misses << ")\n";
}
