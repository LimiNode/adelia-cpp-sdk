# Host-owned provider attempt

`adelia::integration::ProviderAttempt` is a bounded adapter for one
host-assigned provider submission. It validates attempt identity, generation,
deadline and completion bounds, then retains an admitted completion. It does not
own a provider, transport, scheduler, retry policy or external effect.

`accept()` returns a structured `ProviderAttemptAcceptance`. `accepted` means
admission succeeded; `delivery` separately reports `delivered`, known
`rejected` or `uncertain`. A known local rejection can be retried with
`deliver()` without redispatching the provider. A throwing hook is uncertain
and is never retried automatically. Timeout and cancellation close local
admission; they do not prove physical provider cancellation.

`ProviderAttemptAcceptance::delivery_failure` retains the initial local delivery
failure code and up to 256 diagnostic bytes when delivery fails. The admitted
completion remains owned by the attempt after delivered, rejected or uncertain
delivery, until the attempt is moved, replaced or destroyed.

See the declaration in [`ProviderAttempt.hpp`](../src/adelia/integration/ProviderAttempt.hpp)
and the offline [`fake_http.cpp`](../examples/developer_guide/fake_http.cpp).
The host serializes calls and must not move, replace or destroy an attempt from
inside its synchronous delivery callback.
