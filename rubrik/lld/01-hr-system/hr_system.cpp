// Workday-style HR system: low-level design in C++ (see README.md for the reasoning).
// Build: g++ -std=c++17 -Wall -pthread hr_system.cpp -o hr && ./hr
//
// Patterns used, and why:
//  - Factory   (EmployeeFactory)   : one place decides which salary rule and leave allowance each
//                                    employee type gets; adding "Intern" doesn't touch HRSystem.
//  - Strategy  (SalaryCalculator)  : pay rules differ by employee type and change often.
//  - Observer  (HRListener)        : email, audit log, payroll sync react to events without
//                                    HRSystem knowing about any of them.
//  - Facade    (HRSystem)          : the one class callers use; it also owns the lock.
#include <iostream>
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <cassert>
using namespace std;

// ---------- Strategy: how each type of employee is paid ----------
class SalaryCalculator {
public:
    virtual ~SalaryCalculator() {}
    virtual double monthlyPay(double rate, int hoursWorked) const = 0;
};
class SalariedPay : public SalaryCalculator {         // rate = annual salary
public:
    double monthlyPay(double rate, int) const override { return rate / 12; }
};
class HourlyPay : public SalaryCalculator {           // rate = per hour
public:
    double monthlyPay(double rate, int hours) const override { return rate * hours; }
};
class StipendPay : public SalaryCalculator {          // rate = fixed monthly stipend
public:
    double monthlyPay(double rate, int) const override { return rate; }
};

enum class EmployeeType { FullTime, Contractor, Intern };

struct Employee {
    int id;
    string name;
    EmployeeType type;
    int managerId;                                    // -1 for the top of the tree
    string department;
    double rate;                                      // meaning depends on the salary strategy
    int leaveBalance;                                 // days
    shared_ptr<SalaryCalculator> pay;
};

// ---------- Factory: build an employee with the right rules for their type ----------
class EmployeeFactory {
public:
    static Employee create(int id, string name, EmployeeType type, int managerId, string dept, double rate) {
        Employee e{id, name, type, managerId, dept, rate, 0, nullptr};
        switch (type) {
            case EmployeeType::FullTime:   e.pay = make_shared<SalariedPay>(); e.leaveBalance = 24; break;
            case EmployeeType::Contractor: e.pay = make_shared<HourlyPay>();   e.leaveBalance = 0;  break;
            case EmployeeType::Intern:     e.pay = make_shared<StipendPay>();  e.leaveBalance = 12; break;
        }
        return e;
    }
};

// ---------- Leave requests: a small state machine ----------
enum class LeaveStatus { Pending, ManagerApproved, Approved, Rejected };

struct LeaveRequest {
    int id;
    int employeeId;
    int days;
    LeaveStatus status = LeaveStatus::Pending;
};

// ---------- Observer: anything that wants to hear about HR events ----------
class HRListener {
public:
    virtual ~HRListener() {}
    virtual void onEvent(const string& event) = 0;
};
class AuditLog : public HRListener {
public:
    vector<string> lines;
    void onEvent(const string& event) override { lines.push_back(event); }
};

// ---------- Facade: the API callers use ----------
class HRSystem {
    mutex m;                                          // one lock: every method is short, no I/O inside
    map<int, Employee> employees;
    map<int, LeaveRequest> leaves;
    vector<HRListener*> listeners;
    int nextLeaveId = 1;
    static const int HR_APPROVAL_OVER_DAYS = 5;       // longer leave also needs HR sign-off

    void notify(const string& event) { for (auto* l : listeners) l->onEvent(event); }
    Employee& get(int id) {
        auto it = employees.find(id);
        if (it == employees.end()) throw invalid_argument("no employee " + to_string(id));
        return it->second;
    }

public:
    void subscribe(HRListener* l) { lock_guard<mutex> lock(m); listeners.push_back(l); }

    void hire(const Employee& e) {
        lock_guard<mutex> lock(m);
        employees[e.id] = e;
        notify("hired " + e.name);
    }

    // Returns the request id, or -1 if the employee doesn't have enough leave.
    int applyLeave(int employeeId, int days) {
        lock_guard<mutex> lock(m);
        Employee& e = get(employeeId);
        if (days <= 0 || days > e.leaveBalance) return -1;
        int id = nextLeaveId++;
        leaves[id] = {id, employeeId, days};
        notify(e.name + " applied for " + to_string(days) + " days");
        return id;
    }

    // Manager approves first; leave longer than HR_APPROVAL_OVER_DAYS then needs HR.
    // Returns false if this approver isn't allowed to act on the request right now.
    bool approve(int approverId, int requestId, bool approverIsHR) {
        lock_guard<mutex> lock(m);
        auto it = leaves.find(requestId);
        if (it == leaves.end()) return false;
        LeaveRequest& r = it->second;
        Employee& e = get(r.employeeId);

        if (r.status == LeaveStatus::Pending && approverId == e.managerId) {
            r.status = (r.days > HR_APPROVAL_OVER_DAYS) ? LeaveStatus::ManagerApproved : LeaveStatus::Approved;
        } else if (r.status == LeaveStatus::ManagerApproved && approverIsHR) {
            r.status = LeaveStatus::Approved;
        } else {
            return false;                              // wrong person, or wrong state
        }
        if (r.status == LeaveStatus::Approved) {
            if (r.days > e.leaveBalance) { r.status = LeaveStatus::Rejected; return false; }   // balance changed meanwhile
            e.leaveBalance -= r.days;
            notify(e.name + "'s leave approved");
        }
        return true;
    }

    bool reject(int approverId, int requestId) {
        lock_guard<mutex> lock(m);
        auto it = leaves.find(requestId);
        if (it == leaves.end()) return false;
        LeaveRequest& r = it->second;
        if (r.status == LeaveStatus::Approved || r.status == LeaveStatus::Rejected) return false;
        if (approverId != get(r.employeeId).managerId) return false;
        r.status = LeaveStatus::Rejected;
        notify(get(r.employeeId).name + "'s leave rejected");
        return true;
    }

    LeaveStatus status(int requestId) { lock_guard<mutex> lock(m); return leaves.at(requestId).status; }
    int leaveBalance(int id)          { lock_guard<mutex> lock(m); return get(id).leaveBalance; }

    // hours: employee id -> hours worked this month (only matters for hourly staff)
    map<int, double> runPayroll(const map<int, int>& hours) {
        lock_guard<mutex> lock(m);
        map<int, double> payslips;
        for (auto& [id, e] : employees) {
            int h = hours.count(id) ? hours.at(id) : 0;
            payslips[id] = e.pay->monthlyPay(e.rate, h);
        }
        notify("payroll run for " + to_string(payslips.size()) + " employees");
        return payslips;
    }

    vector<string> directReports(int managerId) {
        lock_guard<mutex> lock(m);
        vector<string> names;
        for (auto& [id, e] : employees) if (e.managerId == managerId) names.push_back(e.name);
        return names;
    }
};

int main() {
    HRSystem hr;
    AuditLog audit;
    hr.subscribe(&audit);

    hr.hire(EmployeeFactory::create(1, "Asha",  EmployeeType::FullTime,   -1, "Eng", 2400000));
    hr.hire(EmployeeFactory::create(2, "Ravi",  EmployeeType::FullTime,    1, "Eng", 1800000));
    hr.hire(EmployeeFactory::create(3, "Meera", EmployeeType::Contractor,  1, "Eng", 2000));
    hr.hire(EmployeeFactory::create(4, "Kabir", EmployeeType::Intern,      2, "Eng", 50000));

    // Short leave: the manager's approval is enough.
    int r1 = hr.applyLeave(2, 3);
    assert(r1 > 0 && !hr.approve(4, r1, false));       // an intern can't approve their manager's leave
    assert(hr.approve(1, r1, false) && hr.status(r1) == LeaveStatus::Approved);
    assert(hr.leaveBalance(2) == 21);

    // Long leave: manager, then HR.
    int r2 = hr.applyLeave(2, 10);
    assert(hr.approve(1, r2, false) && hr.status(r2) == LeaveStatus::ManagerApproved);
    assert(hr.leaveBalance(2) == 21);                  // nothing deducted until fully approved
    assert(hr.approve(99, r2, true) && hr.status(r2) == LeaveStatus::Approved);
    assert(hr.leaveBalance(2) == 11);

    assert(hr.applyLeave(3, 1) == -1);                 // contractors have no leave balance
    int r3 = hr.applyLeave(4, 2);
    assert(hr.reject(2, r3) && hr.status(r3) == LeaveStatus::Rejected);

    auto pay = hr.runPayroll({{3, 160}});
    assert(pay[1] == 200000 && pay[3] == 320000 && pay[4] == 50000);
    assert((hr.directReports(1) == vector<string>{"Ravi", "Meera"}));
    assert(audit.lines.size() == 11);
    cout << "hr_system OK\n";
}
