# 6. External services: host, HTTP and memory

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Previous](05-workflows.md) · [Contents](README.md) · [Русский](../ru/06-host-and-providers.md) · [Next](07-replay-and-storage.md)

## 6.1. The host owns external resources

An INodeBehavior transition should not open a socket or query a database to
obtain an unrecorded result. Re-execution could see different data or repeat an
effect. The host receives events, performs I/O through its adapters, records
observations and submits typed ingress. Nodes compute from supplied inputs.

graph_config::decode, validate and encode operate on the configuration
document. NodeImplementationRegistry permits implementation tokens;
HostFactory::create_behavior constructs registered behavior. JSON describes
configuration and topology, not arbitrary executable C++.

EmbeddedGraphHost lifecycle is prepare → start → deliver/drain → stop →
shutdown. Start returns a generation; samples must match the active binding
and generation. Old samples are not current after stop. See
[embedded_graph_host](../../../examples/embedded_graph_host/main.cpp),
[embedded_graph_consumer](../../../examples/embedded_graph_consumer/main.cpp)
and [mgc_integration_demo](../../../examples/mgc_integration_demo/main.cpp).

managed_transition admits runtime ingress and processes ready work;
host_managed_stream enqueues samples in a bounded host component queue.
The supported stream profile drops the oldest sample on overflow.
deliver_report returns admission, event identity, optional RunReport,
dropped_oldest and failure. Successful legacy deliver does not establish a
successful transition. A future sample can remain queued.

Use advance_time_to(1000) and run_pending(max_steps) to continue admitted
managed work. drain() is stream-only. SystemClock/custom IClock own their time.
The active host requires serialized access; calls from callbacks are rejected.
StepLimit in the rich report preserves work for explicit continuation; legacy
deliver returns budget_exceeded and stops the host. Ordinary rejection does not
stop it; operational failure preserves observed progress and releases resources.

## 6.2. Simulated HTTP request

```text
[t=0]   request req-1 to /weather
[t=150] completion req-1: 200, temperature=23.5
[t=150] runtime accepts observation and updates view
```

The request DTO carries identity, scope, deadline and generation. A fake
provider returns a recorded response/timeout and due time. At delivery,
the host checks generation and request identity before ingress. HTTP error
status is observation data, not necessarily a failure of the runtime.

[fake_http.cpp](../../../examples/developer_guide/fake_http.cpp) and
[provider_support.hpp](../../../examples/developer_guide/provider_support.hpp)
implement this application example without sockets or curl. A second request
times out at t=1000 and its fake completion at t=5000 is rejected as stale.
Timeout does not prove that a real server made no change; do not blindly
retry external effects. The support header is application code; the public
`ProviderAttempt` API is described in its [contract](../../PROVIDER_ATTEMPT.md).

## 6.3. Memory recall

IMemoryBackend exposes MemoryWriteRequest, MemoryRecallRequest and
MemoryRecallResult. FakeMemoryBackend keeps RAM records and distinguishes
matches, no_matches and backend_unavailable. Call it from the host, not from
transition.

[memory_recall.cpp](../../../examples/developer_guide/memory_recall.cpp) checks
request/result binding, virtual delay, empty results and unavailable storage.

```text
t=100 matches: temperature: 22 C
t=200 no_matches
t=300 backend_unavailable
recorded ingress replayed; backend searches=3
```

The fake searches byte substrings under scope and limit; it does not perform
semantic search. Empty provenance is permitted for the fake; nonempty
references undergo structural checks. Actual adapters own provenance
according to their contracts. Replay uses recorded ingress without a new
recall. Wrong scope and binding are checked separately from search results.

## 6.4. Background maintenance

[memory_maintenance.cpp](../../../examples/developer_guide/memory_maintenance.cpp)
models reindex work as a coordinator attempt while recall and heartbeat
remain available. The host checks exact run/plan/frontier/attempt before
admitting the completion.

```text
0 ms     reindex started (attempt R1)
200 ms   recall result from existing index
1000 ms  heartbeat
5000 ms  reindex completion R1 accepted
```

Late completion after cancellation or replacement is rejected. This
demonstrates coordination, not a multithreaded runtime, real reindexing,
atomic index swap or database consistency. A real worker can run separately,
but mutations are serialized at the host boundary. An Agent Memory CPP
adapter is separate future work. The
[example catalogue](../../../examples/developer_guide/README.md) has commands
and expected outputs. No real model, database, socket or sleeping callback
is needed for these examples.

## 6.5. Two host-side interfaces

Excerpt from `main` in [memory_recall.cpp](../../../examples/developer_guide/memory_recall.cpp),
after `using namespace adelia; using namespace guide;`:

```cpp
FakeMemoryBackend memory;
const auto written = checked(memory.write({"demo", text("temperature: 22 C"), {}}));
require(written.stored, "fake memory write failed");
```

`write` returns `MemoryWriteResult`; `recall` returns `MemoryRecallResult` with
a separate status. `no_matches` is a successful search without a match;
`backend_unavailable` is a different observation, not an empty successful search.

Public `ProviderAttempt` tracks one external request. `create` validates the
request identity, limits, deadline and generation; the delivery hook is optional.
It does not dispatch provider work. After admission, `accept` automatically
calls the supplied hook synchronously and reports its delivery result separately.

Save this program beside
[graph_support.hpp](../../../examples/developer_guide/graph_support.hpp).
The host supplies a recorded completion; the callback simulates a full local
queue on its first call and confirms delivery on its second. It captures local
objects that remain alive until the attempt is destroyed.

```cpp
#include "graph_support.hpp"
#include <adelia/integration/ProviderAttempt.hpp>

#include <iostream>

int main() try {
    using namespace adelia;
    using namespace adelia::integration;
    using guide::checked;
    using guide::require;
    int calls = 0;
    std::string delivered;
    auto attempt = checked(ProviderAttempt::create(
        {"read-1", "read", "weather", 100, 1},
        [&](const ProviderAttemptCompletion& completion) {
            if (++calls == 1) return Result<void>::failure(
                {FailureCode::transition_rejected, "local queue full", true});
            delivered = completion.payload;
            return Result<void>::success();
        }));
    const ProviderAttemptCompletion completion{
        "read-1", 1, 10, ProviderAttemptOutcome::success, "23.5 C"};
    const auto admission = checked(attempt.accept(completion, 10));
    require(admission.admitted(), "provider response not admitted");
    require(admission.delivery == ProviderAttemptDeliveryState::rejected,
            "expected a known local delivery refusal");
    require(calls == 1 && delivered.empty() && admission.delivery_failure,
            "accept must invoke the hook and report its refusal");
    const auto delivery = checked(attempt.deliver());
    require(delivery == ProviderAttemptDeliveryState::delivered,
            "local delivery retry failed");
    require(calls == 2 && delivered == completion.payload,
            "retained response not delivered");
    const auto duplicate = checked(attempt.accept(completion, 10));
    require(!duplicate.admitted() && calls == 2,
            "duplicate response caused another delivery");
    std::cout << "provider admitted; local delivery retried; hook calls=2\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

Expected output:

```text
provider admitted; local delivery retried; hook calls=2
```

`checked(accept(...))` checks the outer `Result`. `admitted()` then checks
provider-result admission, while `delivery` reports the separate local step.
A known callback refusal retains the response; `deliver()` retries only that
local step, without sending the provider request again. A callback must return
ordinary failure only when it definitely did not deliver the completion.

| Operation | Behavior |
| --- | --- |
| `create(request, hook, limits)` | Validates the bounded request; `hook` may be omitted |
| `accept(completion, now)` | Checks binding, generation, time and bounds; retains an admitted response and invokes a supplied hook |
| `deliver()` | Continues delivery of the retained response after a known refusal, without redispatch |
| `cancel(now)` / `expire(now)` | Closes local admission; does not prove external work stopped |

With no hook, an admitted response is retained and delivery is reported as
`delivered`; no callback or runtime ingress occurs. A hook exception marks
delivery `uncertain` and prevents another hook invocation. The host must
reconcile that uncertainty. Neither outcome proves an external effect or
provides exactly-once execution. See the
[ProviderAttempt contract](../../PROVIDER_ATTEMPT.md) and its use in
[coding_agent.cpp](../../../examples/developer_guide/coding_agent.cpp).
