# Rubrik LLD · Text editor with undo and redo

**Reported:** fresher question list. Listed discussion points: a simple buffer versus a rope or gap buffer for large documents with frequent edits, and adding undo and redo.

**This one plays to your background:** you work on Google's Editors team. Expect follow-ups where your real experience is the strongest answer (collaborative editing, large documents), and bring it up yourself.

**Code:** [editor.cpp](editor.cpp), a gap buffer plus undo and redo with the Command pattern, with tests.
Build with `g++ -std=c++17 -Wall editor.cpp -o editor && ./editor`.

## Model solution

### Clarifying questions
| Question | Assumption |
|---|---|
| Plain text or rich text? | Plain text first |
| Document size? | Up to a few MB; mention what changes for 100s of MB |
| Operations? | Type at the cursor, backspace, move the cursor, undo, redo |
| One user or collaborative? | One user; collaboration as a follow-up |

### Requirements
- **Functional:** insert and delete at the cursor; move the cursor; unlimited undo and redo; a new edit after undo discards the redo history.
- **Non-functional:** typing must feel instant (O(1) per keystroke near the cursor); memory proportional to the text.

### Choosing the data structure
| Structure | Insert at cursor | Move cursor | Notes |
|---|---|---|---|
| `std::string` | O(n): shifts everything after | O(1) | Fine for small text only |
| **Gap buffer** | **O(1)** | O(distance moved) | Simple; great because edits cluster near the cursor. Emacs uses it. |
| Rope (balanced tree of strings) | O(log n) | O(log n) | Best for huge files and edits far apart |
| Piece table | O(pieces) | | Original file never copied; VS Code uses a variant |

Pick the **gap buffer** and name the rope as the scaling answer.

**How the gap buffer works:** the text lives in one array with an empty gap at the cursor: `Hello|______|world`. Typing fills the gap from the left. Moving the cursor left by *k* copies *k* characters from before the gap to after it. When the gap is full, double the array.

### Class diagram

![Class diagram](classes.png)

*Source: [classes.mermaid](classes.mermaid)*

### Patterns and why each fits
| Pattern | Where | Why here |
|---|---|---|
| **Command** | `EditCommand` with `InsertCommand` and `DeleteCommand` | Each edit is an object that can do and undo itself. Undo and redo become two stacks: undo pops from one and pushes to the other. |
| *Memento (alternative)* | | Save whole snapshots instead of commands. Simpler but uses far more memory; fine only for tiny documents. Say why you didn't pick it. |

### Key flow: undo after a delete
1. `backspace(6)` creates a `DeleteCommand`. Executing it removes `world!` **and remembers it**.
2. The command goes on the undo stack; the redo stack is cleared.
3. `undo()` pops it, re-inserts `world!` at the same position, and pushes it onto the redo stack.
4. `redo()` pops it and executes it again.

### Thread safety
- An editor has one writer (the user's typing thread). The usual design is single-threaded edits, with background work (spell check, autosave) reading a **snapshot**, not the live buffer.
- If several threads must edit, put one mutex around each command's execute and undo; commands are short, so a single lock is fine.

### Extensions to mention
- **Grouping:** typing "hello" quickly should undo as one step: merge consecutive insert commands within a short time window.
- **Huge files:** switch to a rope, or a piece table that never copies the original file.
- **Collaborative editing:** two users edit at once, so positions shift under each other. Operational transformation (Google Docs) or CRDTs adjust each incoming edit against concurrent ones. This is where your own experience is worth more than any textbook answer.
- **Persistence:** autosave by appending commands to a log, which also gives crash recovery.

## Points a strong answer also covers
- Compare string vs gap buffer vs rope in a small table before choosing.
- Explain why the redo stack is cleared on a new edit.
- Make the delete command store the deleted text; without it, undo can't work.
- Connect to collaborative editing from your own work.
