# Rubrik LLD · Workday-style HR system

**Reported:** SDE intern, low-level design round: "Design a Workday-like HR system covering most functionalities."

**Code:** [hr_system.cpp](hr_system.cpp), runnable, with tests in `main`.
Build with `g++ -std=c++17 -Wall -pthread hr_system.cpp -o hr && ./hr`.

## Model solution

### Clarifying questions
"Most functionalities" is deliberately open. Pick a scope out loud and confirm it:

| Area | In scope for 45 minutes | Out of scope (mention, don't build) |
|---|---|---|
| People | Employees, types (full-time, contractor, intern), manager tree, departments | Hiring pipeline, performance reviews |
| Leave | Apply, manager approval, HR approval for long leave, balance | Holiday calendars, accrual over time |
| Pay | Monthly payroll with different rules per type | Tax, benefits, bank transfers |
| Events | Notify email, audit log, other systems | Real email delivery |

### Requirements
- **Functional:** hire employees; apply for leave; approve or reject in the right order by the right person; deduct balance only on final approval; run payroll; list direct reports.
- **Non-functional:** easy to add employee types and pay rules; other systems can react to events without changing core code; safe when several managers act at once.

### Entities
- **Employee**: id, name, type, manager, department, pay rate, leave balance, and a pay rule.
- **LeaveRequest**: a small state machine: `Pending → Approved` (short leave), or `Pending → ManagerApproved → Approved` (long leave), or `→ Rejected`.
- **SalaryCalculator**: how one type of employee is paid.
- **HRListener**: anything that wants to hear about events.
- **HRSystem**: the facade callers use.

### Class diagram

![Class diagram](classes.png)

*Source: [classes.mermaid](classes.mermaid)*

### Patterns and why each fits
| Pattern | Where | Why here |
|---|---|---|
| **Strategy** | `SalaryCalculator` with salaried, hourly and stipend versions | Pay rules differ by type and change often. A new rule is a new class, not another `if` in payroll (open/closed principle). |
| **Factory** | `EmployeeFactory::create` | One place decides which pay rule and starting leave each type gets. |
| **Observer** | `HRListener`, e.g. `AuditLog` | Email, audit and payroll sync react to events; `HRSystem` doesn't know they exist. |
| **Facade** | `HRSystem` | One small API for callers, and the natural place for the lock. |
| *Singleton (not used)* | | Tempting for `HRSystem`, but it makes testing harder. Pass one instance in instead, and say why. |

### Key flow: long leave
1. `applyLeave(Ravi, 10)` checks the balance and creates a `Pending` request.
2. `approve(manager, id)`: Ravi's manager approves. 10 days is over the 5-day limit, so it becomes `ManagerApproved`; no balance is deducted yet.
3. `approve(hr, id, isHR = true)`: HR approves. Only now does the balance drop, and listeners hear "approved".
4. Any other person, or any other order, returns `false`.

### Thread safety
- Two managers approving at once, or a leave being approved while payroll runs, both touch shared maps. Every public method takes **one mutex** for its whole body. That's correct and simple because each method is short and does no I/O.
- **Re-check at final approval.** The balance is checked again when the leave is finally approved, because another request may have used it up since it was applied for.
- **Scaling up:** a lock per employee would let different employees proceed in parallel; operations touching two employees (e.g. a manager change) would take both locks in id order to avoid deadlock. Listeners should be called *outside* the lock in a real system, because a slow email sender shouldn't block HR.

### Extensions to mention
- Persist to a database with one table per entity; the state machine maps to a `status` column with allowed transitions.
- Approval chains of any length: replace the two fixed steps with a list of approver rules (Chain of Responsibility).
- Holiday calendars and leave accrual as more strategies.

## Points a strong answer also covers
- Define scope in the first five minutes; the question is intentionally huge.
- Draw the leave state machine, and say who may move it between which states.
- Name each pattern **with the reason it fits**, not as a list.
- Say where the lock is and what it protects before the interviewer asks "is this thread-safe?".
