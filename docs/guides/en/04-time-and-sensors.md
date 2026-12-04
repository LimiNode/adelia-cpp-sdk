# 4. Logical time: sensors and long-running operations

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Previous](03-ports-and-payload.md) · [Contents](README.md) · [Русский](../ru/04-time-and-sensors.md) · [Next](05-workflows.md)

## 4.1. Time is an input to the model

sleep_for(5s) blocks a thread. For deterministic testing, ManualClock stores
logical time that the host advances through runtime. SystemClock provides
steady-clock time but does not create an autonomous scheduler.

```text
Logical t, ms:   0       1000                  4999 5000
                   |---------|----------------------|----|
                   start     heartbeat              wait result ready
```

Ready work runs without waiting five wall-clock seconds. A future message does
not advance ManualClock by itself. Each continuing runtime owns a separate
mutable ManualClock binding.

EmbeddedGraphHost exposes advance_time_to(t) and run_pending(max_steps) for
admitted runtime work without new ingress. drain() services the host-managed
stream queue, not the general pending runtime queue. For SystemClock or a custom
IClock, call run_pending; the host does not change those clocks. See
[embedded_graph_host](../../../examples/embedded_graph_host/main.cpp).

## 4.2. Temperature monitor

[temperature_sensor.cpp](../../../examples/developer_guide/temperature_sensor.cpp)
simulates three readings at 0, 1000 and 2000 ms and one threshold crossing
above 28°C. Its DTO and codec come from chapter 3. The source publishes each
sample; runtime routes it to the display and threshold nodes. The example
checks no early delivery, three display observations and one alert.

```text
t=0: 21.0 C OK
t=1000: 22.5 C OK
t=2000: 29.0 C ALERT
```

Invalid values are rejected by the codec before submit. The node cannot
receive a measurement that has not been admitted.

## 4.3. Five seconds without sleeping inside a callback

[logical_time.cpp](../../../examples/developer_guide/logical_time.cpp)
submits a prepared fake completion at t=5000 and an independent heartbeat
at t=1000. At t=4999 the completion is still pending. No sleep or real network
is used.

```text
t=0: job submitted
t=1000: heartbeat processed
t=4999: search still pending
t=5000: search result accepted
```

This models the delivery of a known fake result, not a real search operation.
A real worker can finish earlier or later. The host checks request/attempt
identity and freshness and records the observed result before ingress.
A logical timestamp is not evidence that a worker completed. A separate
worker must not mutate runtime concurrently; the host serializes delivery.
There is no --real-time example mode.

## 4.4. Deadlines

ExecutionBudget::deadline is a logical boundary checked before and after a
transition. It is not a watchdog, guaranteed callback interruption or HTTP
request timeout. A provider has a separate deadline. Timeout/unknown outcomes
can close local admission and reject a late response without proving that
a remote action never happened.

The next chapter introduces work identities, attempts and a coordinator.

## 4.5. Checking time in code

Complete [logical_time.cpp](../../../examples/developer_guide/logical_time.cpp), with `graph_support.hpp` beside it:

```cpp
#include "graph_support.hpp"

#include <iostream>

int main() try {
    auto graph = guide::make_text_runtime("logical-time");
    guide::submit(graph, "heartbeat", 1000);
    guide::submit(graph, "search complete", 5000);
    guide::require(graph.runtime->run().stop_reason == adelia::RunStopReason::FuturePending, "expected future work");
    std::cout << "t=0: job submitted\n";
    guide::checked(graph.runtime->advance_time_to(1000));
    guide::require(graph.runtime->run().committed == 1U && guide::state(graph) == "heartbeat", "heartbeat blocked");
    std::cout << "t=1000: heartbeat processed\n";
    guide::checked(graph.runtime->advance_time_to(4999));
    guide::require(graph.runtime->run().processed == 0U, "completion delivered early");
    std::cout << "t=4999: search still pending\n";
    guide::checked(graph.runtime->advance_time_to(5000));
    guide::require(graph.runtime->run().committed == 1U && guide::state(graph) == "search complete", "completion missing");
    std::cout << "t=5000: search result accepted\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

At t=4999 the program checks `processed == 0`; at t=5000 it requires exactly one commit. No ready work does not mean external work has finished. Use chapter 1’s CTest selector with `logical_time`.
