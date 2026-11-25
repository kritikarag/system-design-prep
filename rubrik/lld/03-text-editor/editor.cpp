// Text editor with a gap buffer and undo/redo (Command pattern).
// Build: g++ -std=c++17 -Wall editor.cpp -o editor && ./editor
//
// Patterns used, and why:
//  - Command (EditCommand) : every change is an object that knows how to do AND undo itself,
//                            so undo/redo is two stacks of commands.
// Data structure:
//  - Gap buffer: the text sits in one array with an empty "gap" at the cursor. Typing fills the
//    gap (O(1)); moving the cursor shifts characters across it (O(distance moved)). Editors
//    type near the cursor most of the time, which is why this works well.
#include <iostream>
#include <string>
#include <vector>
#include <memory>
#include <stack>
#include <algorithm>
#include <cassert>
using namespace std;

// ---------- Gap buffer ----------
class GapBuffer {
    vector<char> buf;
    int gapStart = 0, gapEnd = 0;           // the gap is buf[gapStart, gapEnd)

    void grow() {                           // double the space when the gap is used up
        int oldSize = buf.size(), newSize = max(16, oldSize * 2);
        int tail = oldSize - gapEnd;        // characters after the gap
        vector<char> bigger(newSize);
        copy(buf.begin(), buf.begin() + gapStart, bigger.begin());
        copy(buf.begin() + gapEnd, buf.end(), bigger.end() - tail);
        gapEnd = newSize - tail;
        buf.swap(bigger);
    }

public:
    int length() const { return buf.size() - (gapEnd - gapStart); }
    int cursor() const { return gapStart; }

    void moveCursor(int pos) {              // shift characters across the gap
        pos = max(0, min(pos, length()));
        while (gapStart > pos) buf[--gapEnd] = buf[--gapStart];
        while (gapStart < pos) buf[gapStart++] = buf[gapEnd++];
    }
    void insert(const string& s) {          // insert at the cursor; the cursor ends after it
        for (char c : s) {
            if (gapStart == gapEnd) grow();
            buf[gapStart++] = c;
        }
    }
    string erase(int n) {                   // delete n characters BEFORE the cursor (backspace)
        n = min(n, gapStart);
        string removed(buf.begin() + gapStart - n, buf.begin() + gapStart);
        gapStart -= n;
        return removed;
    }
    string text() const {
        return string(buf.begin(), buf.begin() + gapStart) + string(buf.begin() + gapEnd, buf.end());
    }
};

// ---------- Command ----------
class EditCommand {
public:
    virtual ~EditCommand() {}
    virtual void execute(GapBuffer& doc) = 0;
    virtual void undo(GapBuffer& doc) = 0;
};

class InsertCommand : public EditCommand {
    int pos; string text;
public:
    InsertCommand(int pos, string text) : pos(pos), text(text) {}
    void execute(GapBuffer& doc) override { doc.moveCursor(pos); doc.insert(text); }
    void undo(GapBuffer& doc) override    { doc.moveCursor(pos + text.size()); doc.erase(text.size()); }
};

class DeleteCommand : public EditCommand {   // delete `count` characters ending at `end`
    int end, count; string removed;          // remembers what it deleted, so undo can put it back
public:
    DeleteCommand(int end, int count) : end(end), count(count) {}
    void execute(GapBuffer& doc) override { doc.moveCursor(end); removed = doc.erase(count); }
    void undo(GapBuffer& doc) override    { doc.moveCursor(end - removed.size()); doc.insert(removed); }
};

// ---------- Editor: owns the document and the history ----------
class Editor {
    GapBuffer doc;
    stack<unique_ptr<EditCommand>> undoStack, redoStack;

    void run(unique_ptr<EditCommand> cmd) {
        cmd->execute(doc);
        undoStack.push(move(cmd));
        while (!redoStack.empty()) redoStack.pop();   // a new edit makes the old "future" invalid
    }

public:
    void type(const string& s) { run(make_unique<InsertCommand>(doc.cursor(), s)); }
    void backspace(int n = 1)  { if (doc.cursor() > 0) run(make_unique<DeleteCommand>(doc.cursor(), n)); }
    void moveTo(int pos)       { doc.moveCursor(pos); }      // moving isn't an edit: not undoable

    bool undo() {
        if (undoStack.empty()) return false;
        undoStack.top()->undo(doc);
        redoStack.push(move(undoStack.top()));
        undoStack.pop();
        return true;
    }
    bool redo() {
        if (redoStack.empty()) return false;
        redoStack.top()->execute(doc);
        undoStack.push(move(redoStack.top()));
        redoStack.pop();
        return true;
    }
    string text() const { return doc.text(); }
    int cursor() const  { return doc.cursor(); }
};

int main() {
    Editor e;
    e.type("Hello world");
    assert(e.text() == "Hello world" && e.cursor() == 11);

    e.moveTo(5);
    e.type(",");                              // "Hello, world"
    e.moveTo(12);
    e.type("!");                              // "Hello, world!"
    assert(e.text() == "Hello, world!");

    e.backspace(6);                           // delete "world!"
    assert(e.text() == "Hello, ");

    assert(e.undo() && e.text() == "Hello, world!");
    assert(e.undo() && e.text() == "Hello, world");
    assert(e.redo() && e.text() == "Hello, world!");

    e.undo();
    e.type("?");                              // a new edit clears the redo history
    assert(e.text() == "Hello, world?" && !e.redo());

    while (e.undo()) {}
    assert(e.text().empty());

    Editor big;                               // grow the buffer many times
    for (int i = 0; i < 1000; i++) big.type("ab");
    big.moveTo(1);
    big.type("X");
    assert(big.text().size() == 2001 && big.text().substr(0, 3) == "aXb");
    cout << "editor OK\n";
}
