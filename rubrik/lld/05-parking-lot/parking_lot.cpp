// Car and truck parking lot (1-D): low-level design in C++ (see README.md).
// Build: g++ -std=c++17 -Wall -pthread parking_lot.cpp -o parking && ./parking
//
// A row of N spots. A car takes 1 spot, a truck takes 2 ADJACENT spots.
// Patterns used, and why:
//  - Factory  (VehicleFactory)       : one place maps a vehicle type to its size; adding a bus
//                                      (3 spots) is one line.
//  - Strategy (SpotAllocator)        : how to choose spots (first free, or best fit to keep pairs
//                                      free for trucks) changes without touching ParkingLot.
//  - Strategy (FeeCalculator)        : pricing rules change independently too.
#include <iostream>
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <optional>
#include <stdexcept>
#include <cassert>
using namespace std;

// ---------- Vehicles ----------
enum class VehicleType { Car, Truck };

struct Vehicle {
    string plate;
    VehicleType type;
    int size;                                       // spots needed
};

class VehicleFactory {
public:
    static Vehicle create(const string& plate, VehicleType type) {
        switch (type) {
            case VehicleType::Car:   return {plate, type, 1};
            case VehicleType::Truck: return {plate, type, 2};
        }
        throw invalid_argument("unknown vehicle type");
    }
};

// ---------- Strategy: choose where a vehicle goes ----------
// spots[i] == 0 means free. Return the first spot of a free run of `size`, or -1.
class SpotAllocator {
public:
    virtual ~SpotAllocator() {}
    virtual int choose(const vector<int>& spots, int size) = 0;
};

class FirstFit : public SpotAllocator {             // the first free run that fits
public:
    int choose(const vector<int>& spots, int size) override {
        int run = 0;
        for (int i = 0; i < (int)spots.size(); i++) {
            run = spots[i] == 0 ? run + 1 : 0;
            if (run == size) return i - size + 1;
        }
        return -1;
    }
};

class BestFit : public SpotAllocator {              // the SMALLEST free run that fits, so cars fill
public:                                             // single gaps and leave long runs for trucks
    int choose(const vector<int>& spots, int size) override {
        int best = -1, bestLen = 1 << 30, n = spots.size();
        for (int i = 0; i < n; ) {
            if (spots[i] != 0) { i++; continue; }
            int j = i;
            while (j < n && spots[j] == 0) j++;     // free run is [i, j)
            int len = j - i;
            if (len >= size && len < bestLen) { best = i; bestLen = len; }
            i = j;
        }
        return best;
    }
};

// ---------- Strategy: pricing ----------
class FeeCalculator {
public:
    virtual ~FeeCalculator() {}
    virtual int fee(const Vehicle& v, int hours) const = 0;
};
class PerSpotHourly : public FeeCalculator {        // 40 per spot per started hour
public:
    int fee(const Vehicle& v, int hours) const override { return 40 * v.size * max(1, hours); }
};

// ---------- Tickets and the lot ----------
struct Ticket {
    int id;
    Vehicle vehicle;
    int firstSpot;
    int entryHour;
};

class ParkingLot {
    mutex m;
    vector<int> spots;                              // 0 = free, otherwise the ticket id parked there
    map<int, Ticket> active;
    int nextTicket = 1;
    unique_ptr<SpotAllocator> allocator;
    unique_ptr<FeeCalculator> pricing;

public:
    ParkingLot(int size, unique_ptr<SpotAllocator> a, unique_ptr<FeeCalculator> f)
        : spots(size, 0), allocator(move(a)), pricing(move(f)) {}

    // Returns a ticket, or nothing if there's no room. Find + mark happen under one lock,
    // so two threads can never be given the same spot.
    optional<Ticket> park(const Vehicle& v, int hourNow) {
        lock_guard<mutex> lock(m);
        int at = allocator->choose(spots, v.size);
        if (at == -1) return nullopt;
        Ticket t{nextTicket++, v, at, hourNow};
        for (int k = 0; k < v.size; k++) spots[at + k] = t.id;
        active[t.id] = t;
        return t;
    }

    // Returns the fee, or -1 for an unknown ticket.
    int leave(int ticketId, int hourNow) {
        lock_guard<mutex> lock(m);
        auto it = active.find(ticketId);
        if (it == active.end()) return -1;
        Ticket t = it->second;
        for (int k = 0; k < t.vehicle.size; k++) spots[t.firstSpot + k] = 0;
        active.erase(it);
        return pricing->fee(t.vehicle, hourNow - t.entryHour);
    }

    int freeSpots() {
        lock_guard<mutex> lock(m);
        int n = 0;
        for (int s : spots) n += (s == 0);
        return n;
    }
};

ParkingLot* lot;
void driver(int id) {
    for (int i = 0; i < 2000; i++) {
        VehicleType type = (i + id) % 3 == 0 ? VehicleType::Truck : VehicleType::Car;
        auto t = lot->park(VehicleFactory::create("D" + to_string(id), type), 0);
        if (t) assert(lot->leave(t->id, 1) > 0);
    }
}

int main() {
    // BestFit beats FirstFit when the first free run is a pair:
    // [ ][ ][car][ ]  a car arriving: FirstFit takes spot 0 (breaking the pair), BestFit takes 3.
    ParkingLot ff(4, make_unique<FirstFit>(), make_unique<PerSpotHourly>());
    ParkingLot bf(4, make_unique<BestFit>(), make_unique<PerSpotHourly>());
    for (ParkingLot* p : {&ff, &bf}) {
        auto x = p->park(VehicleFactory::create("X", VehicleType::Car), 0);
        auto y = p->park(VehicleFactory::create("Y", VehicleType::Car), 0);
        auto z = p->park(VehicleFactory::create("Z", VehicleType::Car), 0);
        p->leave(x->id, 0); p->leave(y->id, 0);              // spots 0,1 free; 2 taken; 3 free
        (void)z;
        p->park(VehicleFactory::create("W", VehicleType::Car), 0);
    }
    assert(!ff.park(VehicleFactory::create("T1", VehicleType::Truck), 0).has_value());   // pair was broken
    assert(bf.park(VehicleFactory::create("T2", VehicleType::Truck), 0).has_value());    // pair kept

    // Fees: per spot, per started hour.
    ParkingLot fees(10, make_unique<FirstFit>(), make_unique<PerSpotHourly>());
    auto t = fees.park(VehicleFactory::create("TRK", VehicleType::Truck), 9);
    assert(fees.leave(t->id, 12) == 40 * 2 * 3);
    assert(fees.leave(t->id, 12) == -1);                     // ticket already used

    // Many threads.
    lot = new ParkingLot(20, make_unique<BestFit>(), make_unique<PerSpotHourly>());
    vector<thread> ts;
    for (int i = 0; i < 6; i++) ts.emplace_back(driver, i);
    for (auto& th : ts) th.join();
    assert(lot->freeSpots() == 20);
    delete lot;
    cout << "parking_lot OK\n";
}
