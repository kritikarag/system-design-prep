// A tiny Unix-style file system on a simulated disk, to go with README.md.
// Build: g++ -std=c++17 -Wall -pthread mini_fs.cpp -o mini_fs && ./mini_fs
//
// What it models (the parts interviewers ask about):
//  - the disk as an array of fixed-size blocks
//  - a block bitmap and an inode bitmap to find free space
//  - inodes holding a file's metadata and pointers to its data blocks
//  - directories stored as ordinary data: a list of (name -> inode number) entries
//  - path lookup by walking the path one component at a time from the root
// What it leaves out, on purpose: indirect blocks, permissions, journaling, caching.
// Those are explained in README.md.
#include <iostream>
#include <vector>
#include <string>
#include <cstring>
#include <mutex>
#include <sstream>
#include <algorithm>
#include <cassert>
using namespace std;

const int BLOCK_SIZE = 512;
const int NUM_BLOCKS = 256;            // a 128 KB "disk"
const int NUM_INODES = 64;
const int DIRECT_POINTERS = 8;         // so the largest file is 8 x 512 B = 4 KB
const int NAME_LEN = 28;

enum class Type { Free, File, Dir };

struct Inode {
    Type type = Type::Free;
    int size = 0;                      // bytes
    int blocks[DIRECT_POINTERS];       // data block numbers, -1 = not allocated
    Inode() { for (int& b : blocks) b = -1; }
};

struct DirEntry {                      // 32 bytes, stored inside a directory's data blocks
    char name[NAME_LEN];
    int inode;                         // -1 = empty slot
};

class MiniFS {
    vector<vector<char>> disk;         // the block device
    vector<bool> blockUsed;            // block bitmap
    vector<Inode> inodes;              // inode table (inode bitmap = type != Free)
    mutex m;                           // one lock for the whole FS: simple and correct
    static const int ROOT = 0;

    // ---------- allocation ----------
    int allocBlock() {
        for (int b = 0; b < NUM_BLOCKS; b++)
            if (!blockUsed[b]) { blockUsed[b] = true; fill(disk[b].begin(), disk[b].end(), 0); return b; }
        return -1;                     // disk full
    }
    int allocInode(Type t) {
        for (int i = 0; i < NUM_INODES; i++)
            if (inodes[i].type == Type::Free) { inodes[i] = Inode(); inodes[i].type = t; return i; }
        return -1;                     // out of inodes
    }
    void freeInode(int ino) {
        for (int b : inodes[ino].blocks) if (b != -1) blockUsed[b] = false;
        inodes[ino] = Inode();
    }

    // ---------- reading and writing an inode's bytes ----------
    int readBytes(int ino, int offset, char* out, int len) {
        Inode& node = inodes[ino];
        len = max(0, min(len, node.size - offset));
        for (int done = 0; done < len; ) {
            int pos = offset + done;
            int b = node.blocks[pos / BLOCK_SIZE];
            int inBlock = pos % BLOCK_SIZE;
            int n = min(len - done, BLOCK_SIZE - inBlock);
            if (b == -1) memset(out + done, 0, n);           // a hole reads as zeros
            else memcpy(out + done, disk[b].data() + inBlock, n);
            done += n;
        }
        return len;
    }
    bool writeBytes(int ino, int offset, const char* data, int len) {
        Inode& node = inodes[ino];
        if (offset + len > DIRECT_POINTERS * BLOCK_SIZE) return false;   // file too big for this demo
        for (int done = 0; done < len; ) {
            int pos = offset + done;
            int idx = pos / BLOCK_SIZE;
            if (node.blocks[idx] == -1) {                    // allocate blocks only when first written
                node.blocks[idx] = allocBlock();
                if (node.blocks[idx] == -1) return false;    // disk full
            }
            int inBlock = pos % BLOCK_SIZE;
            int n = min(len - done, BLOCK_SIZE - inBlock);
            memcpy(disk[node.blocks[idx]].data() + inBlock, data + done, n);
            done += n;
        }
        node.size = max(node.size, offset + len);
        return true;
    }

    // ---------- directories ----------
    vector<DirEntry> entries(int dir) {
        vector<DirEntry> out(inodes[dir].size / sizeof(DirEntry));
        readBytes(dir, 0, (char*)out.data(), out.size() * sizeof(DirEntry));
        return out;
    }
    int lookupIn(int dir, const string& name) {
        for (auto& e : entries(dir)) if (e.inode != -1 && name == e.name) return e.inode;
        return -1;
    }
    bool addEntry(int dir, const string& name, int ino) {
        auto list = entries(dir);
        DirEntry e{};
        strncpy(e.name, name.c_str(), NAME_LEN - 1);
        e.inode = ino;
        for (size_t i = 0; i < list.size(); i++)              // reuse a freed slot first
            if (list[i].inode == -1) return writeBytes(dir, i * sizeof(DirEntry), (char*)&e, sizeof e);
        return writeBytes(dir, inodes[dir].size, (char*)&e, sizeof e);
    }
    void removeEntry(int dir, const string& name) {
        auto list = entries(dir);
        for (size_t i = 0; i < list.size(); i++)
            if (list[i].inode != -1 && name == list[i].name) {
                list[i].inode = -1;
                writeBytes(dir, i * sizeof(DirEntry), (char*)&list[i], sizeof(DirEntry));
            }
    }

    // ---------- paths ----------
    static vector<string> split(const string& path) {
        vector<string> parts; string part; stringstream ss(path);
        while (getline(ss, part, '/')) if (!part.empty()) parts.push_back(part);
        return parts;
    }
    int resolve(const string& path) {                         // walk from the root, one name at a time
        int cur = ROOT;
        for (auto& name : split(path)) {
            if (inodes[cur].type != Type::Dir) return -1;
            cur = lookupIn(cur, name);
            if (cur == -1) return -1;
        }
        return cur;
    }
    // Split "/a/b/c" into the parent's inode and "c".
    int resolveParent(const string& path, string& last) {
        auto parts = split(path);
        if (parts.empty() || parts.back().size() >= NAME_LEN) return -1;
        last = parts.back();
        parts.pop_back();
        string parent;
        for (auto& p : parts) parent += "/" + p;
        int dir = resolve(parent);
        return (dir != -1 && inodes[dir].type == Type::Dir) ? dir : -1;
    }
    int createNode(const string& path, Type t) {
        string name;
        int dir = resolveParent(path, name);
        if (dir == -1 || lookupIn(dir, name) != -1) return -1;   // no parent, or already exists
        int ino = allocInode(t);
        if (ino == -1) return -1;
        if (!addEntry(dir, name, ino)) { freeInode(ino); return -1; }
        return ino;
    }

public:
    MiniFS() : disk(NUM_BLOCKS, vector<char>(BLOCK_SIZE)), blockUsed(NUM_BLOCKS, false), inodes(NUM_INODES) {
        inodes[ROOT].type = Type::Dir;                        // "mkfs": an empty root directory
    }

    bool mkdir(const string& path)  { lock_guard<mutex> l(m); return createNode(path, Type::Dir) != -1; }
    bool create(const string& path) { lock_guard<mutex> l(m); return createNode(path, Type::File) != -1; }

    bool write(const string& path, int offset, const string& data) {
        lock_guard<mutex> l(m);
        int ino = resolve(path);
        if (ino == -1 || inodes[ino].type != Type::File) return false;
        return writeBytes(ino, offset, data.data(), data.size());
    }
    string read(const string& path, int offset, int len) {
        lock_guard<mutex> l(m);
        int ino = resolve(path);
        if (ino == -1 || inodes[ino].type != Type::File) return "";
        string out(len, '\0');
        out.resize(readBytes(ino, offset, &out[0], len));
        return out;
    }
    vector<string> ls(const string& path) {
        lock_guard<mutex> l(m);
        vector<string> names;
        int dir = resolve(path);
        if (dir == -1 || inodes[dir].type != Type::Dir) return names;
        for (auto& e : entries(dir)) if (e.inode != -1) names.push_back(e.name);
        sort(names.begin(), names.end());
        return names;
    }
    bool unlink(const string& path) {                         // delete a file, or an EMPTY directory
        lock_guard<mutex> l(m);
        string name;
        int dir = resolveParent(path, name);
        if (dir == -1) return false;
        int ino = lookupIn(dir, name);
        if (ino == -1) return false;
        if (inodes[ino].type == Type::Dir)
            for (auto& e : entries(ino)) if (e.inode != -1) return false;   // not empty
        removeEntry(dir, name);
        freeInode(ino);
        return true;
    }
    int freeBlocks() {
        lock_guard<mutex> l(m);
        return count(blockUsed.begin(), blockUsed.end(), false);
    }
};

int main() {
    MiniFS fs;
    int startFree = fs.freeBlocks();

    assert(fs.mkdir("/docs"));
    assert(fs.create("/docs/notes.txt"));
    assert(!fs.create("/docs/notes.txt"));                    // already exists
    assert(!fs.create("/missing/x.txt"));                     // parent doesn't exist

    string text(1300, 'a');                                   // spans three 512-byte blocks
    text.replace(510, 5, "HELLO");                            // crosses the first block boundary
    assert(fs.write("/docs/notes.txt", 0, text));
    assert(fs.read("/docs/notes.txt", 0, 2000) == text);      // read past the end stops at the size
    assert(fs.read("/docs/notes.txt", 510, 5) == "HELLO");

    assert(fs.create("/docs/todo.txt") && fs.mkdir("/docs/old"));
    assert((fs.ls("/docs") == vector<string>{"notes.txt", "old", "todo.txt"}));

    assert(!fs.unlink("/docs"));                              // directory isn't empty
    assert(fs.unlink("/docs/notes.txt"));
    assert((fs.ls("/docs") == vector<string>{"old", "todo.txt"}));
    assert(fs.unlink("/docs/old") && fs.unlink("/docs/todo.txt") && fs.unlink("/docs"));
    assert(fs.freeBlocks() == startFree - 1);                 // all freed except the root directory's block

    assert(fs.create("/big.bin"));
    assert(!fs.write("/big.bin", 0, string(5000, 'x')));     // larger than 8 direct blocks
    cout << "mini_fs OK\n";
}
