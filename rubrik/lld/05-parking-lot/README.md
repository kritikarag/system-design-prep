# Rubrik LLD · Car and truck parking lot (1-D)

**Reported:** Software Engineer, India, 2.5 years' experience, April 2026: "Design a thread-safe parking lot system. The parking lot is one-dimensional. A car occupies 1 spot; a truck occupies 2 consecutive spots. Handle concurrent parking and removal." Asked in a System Coding round, so expect both the class design and real concurrent code.

**Code:** [parking_lot.cpp](parking_lot.cpp), with vehicles, allocation and pricing strategies, tickets and tests.
Build with `g++ -std=c++17 -Wall -pthread parking_lot.cpp -o parking && ./parking`.

**The concurrency-first versions** (blocking `park` with a timeout, and a lock-free version that claims spots with compare-and-swap and rolls back) are problem 23 in your CPP-Concurrency repo: [23_car_truck_parking.cpp](https://github.com/kritikarag/CPP-Concurrency/blob/main/problems/level3/23_car_truck_parking.cpp). This page is the class design.

## Model solution

### Clarifying questions
| Question | Assumption |
|---|---|
| Other vehicle sizes later (bus = 3)? | Yes, so size comes from the vehicle type, not hard-coded |
| What happens when it's full? | `park` returns "no room"; a waiting version is a follow-up |
| Fees? | Per spot, per started hour |
| Many entry and exit gates at once? | Yes: concurrent `park` and `leave` |

### Requirements
- **Functional:** park a vehicle in enough adjacent free spots; issue a ticket; leave with the ticket and pay; report free spots.
- **Non-functional:** two vehicles are never given the same spot; adding a vehicle type or a pricing rule doesn't change `ParkingLot`; trucks shouldn't be locked out by poor placement of cars.

### Class diagram

![Class diagram](classes.png)

*Source: [classes.mermaid](classes.mermaid)*

### Patterns and why each fits
| Pattern | Where | Why here |
|---|---|---|
| **Factory** | `VehicleFactory::create` | Maps a type to its size. A bus is one more line, and nothing else changes. |
| **Strategy** | `SpotAllocator`: first fit or best fit | Placement is the interesting decision (see fragmentation below) and the one interviewers ask you to change. |
| **Strategy** | `FeeCalculator` | Pricing changes independently of parking. |

### Fragmentation: the core insight
Free spots aren't enough; a truck needs two **adjacent** free spots. Cars scattered across the row can leave many free spots but no free pair.

- **First fit** puts each car in the first free spot, even if that splits the only free pair.
- **Best fit** puts each vehicle in the **smallest** free run that fits it, so cars fill single gaps first and longer runs stay available for trucks.

In the tests, with spots 0–1 free, 2 taken and 3 free, a car arriving under first fit takes spot 0 and a truck can no longer park. Under best fit, the car takes spot 3 and the truck still fits in 0–1. This is the same problem as fragmentation in memory allocators, which is why Rubrik calls it a "memory allocation" question.

### Thread safety
- **Find and mark must be one atomic step.** If two threads both find spot 5 free and then both mark it, they're given the same spot. Here, `park` holds one mutex from searching to marking; `leave` holds it while freeing.
- **One lock is the right first answer**: each operation is a short scan of the row.
- **Follow-ups (problem 23):** a blocking `park` that waits on a condition variable until a large enough run frees up, with a timeout; and a lock-free version where each spot is an atomic and a truck claims spot *i*, then *i + 1* with compare-and-swap, releasing *i* if the second claim fails.
- **Truck starvation:** with a steady stream of cars, a waiting truck may never see a free pair. Fix: once a truck has waited too long, reserve a pair so cars skip it, the same idea as writer preference in a reader–writer lock.

### Extensions to mention
- Multiple floors or rows: a `ParkingLot` per row, and a lot-level allocator that picks a row.
- Faster search: keep free runs in a sorted structure by length, so best fit is O(log n) instead of a scan.
- Payments, displays showing free spots per floor (Observer), and reservations.

## Points a strong answer also covers
- Say "fragmentation" early and show the scenario where first fit fails.
- Make find-and-mark one critical section, and explain the race if it isn't.
- Keep vehicle size, placement and pricing as separate, swappable decisions.
