#include "provider_support.hpp"

#include <adelia/integration.hpp>

#include <iostream>

int main() try {
    using namespace guide;
    using namespace adelia::integration;
    FakeProviderQueue<std::string> provider;
    std::string delivered;
    auto fast = checked(ProviderAttempt::create(
        {"req-1", "weather", "GET /weather", 1000, 1},
        [&](const ProviderAttemptCompletion& completion) {
            delivered = completion.payload;
            return adelia::Result<void>::success();
        }));
    const ProviderAttemptCompletion response{
        "req-1", 1, 150, ProviderAttemptOutcome::success,
        "req-1: 200, temperature=23.5"};
    provider.enqueue({{"req-1", "weather", 1}, response.ready_at, response.payload});
    // Fake dispatch: no socket, worker or wall-clock delay.
    require(fast.accept(response, 149).value().disposition == ProviderAttemptDisposition::not_ready,
            "early response accepted");
    auto foreign = response;
    foreign.attempt_id = "other-request";
    require(fast.accept(foreign, 150).value().disposition == ProviderAttemptDisposition::wrong_binding,
            "wrong request accepted");
    foreign = response;
    foreign.generation = 2;
    require(fast.accept(foreign, 150).value().disposition == ProviderAttemptDisposition::wrong_binding,
            "wrong generation accepted");
    foreign = response;
    foreign.ready_at = 151;
    require(fast.accept(foreign, 150).value().disposition == ProviderAttemptDisposition::not_ready,
            "future completion accepted");
    require(provider.pop_ready(149).empty(), "negative checks changed pending work");
    const auto ready = provider.pop_ready(150);
    require(ready.size() == 1, "missing HTTP completion");
    const ProviderAttemptCompletion ready_completion{
        "req-1", 1, ready.front().due, ProviderAttemptOutcome::success, ready.front().result};
    require(fast.accept(ready_completion, 150).value().admitted(),
            "HTTP result rejected");
    require(delivered == ready.front().result, "accepted HTTP result was not delivered");
    require(fast.accept(ready_completion, 150).value().disposition == ProviderAttemptDisposition::duplicate,
            "duplicate accepted");

    auto original = make_text_runtime("http-demo");
    submit(original, ready.front().result, 150); // Recorded external ingress, still pending at t=0.
    const auto checkpoint = checked(original.runtime->snapshot());
    require(checkpoint.pending_signals.size() == 1, "result ingress was not checkpointed");
    original.runtime.reset();
    auto restored = make_text_runtime("http-demo");
    checked(restored.runtime->restore(checkpoint));
    checked(restored.runtime->resume());
    checked(restored.runtime->advance_time_to(149));
    const auto early = restored.runtime->run();
    require(early.processed == 0 && state(restored).empty(), "restored ingress delivered early");
    run_one(restored, 150);
    require(state(restored) == response.payload && provider.dispatches() == 1, "recovery redispatched HTTP");
    std::cout << "t=150 " << state(restored) << '\n';

    auto slow = checked(ProviderAttempt::create(
        {"req-2", "weather", "GET /weather", 1000, 1}));
    provider.enqueue({{"req-2", "weather", 1}, 5000, "req-2: late 200"});
    require(slow.expire(1000) && slow.state() == ProviderAttemptState::expired,
            "incorrect timeout boundary");
    require(!slow.expire(1000), "duplicate timeout accepted");
    submit(restored, "req-2: timeout", 1000);
    run_one(restored, 1000);
    require(provider.pop_ready(4999).empty(), "slow fake completed early");
    const auto late = provider.pop_ready(5000);
    require(late.size() == 1, "missing late fake completion");
    const ProviderAttemptCompletion late_completion{
        "req-2", 1, late.front().due, ProviderAttemptOutcome::success, late.front().result};
    require(slow.accept(late_completion, 5000).value().disposition == ProviderAttemptDisposition::expired,
            "late response continued timed-out request");
    require(state(restored) == "req-2: timeout", "late response changed runtime state");
    std::cout << "t=1000 req-2: timeout; t=5000 late response rejected\n"
              << "recorded ingress resumed; provider dispatches=2; network calls=0\n";
    // A local timeout does not establish that a real external effect was cancelled.
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
