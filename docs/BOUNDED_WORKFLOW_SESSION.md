# Bounded workflow recovery

The exported workflow and integration APIs cover a bounded local profile: one
validated fixed plan, one serialized owner and explicit continuation after
reopen. Recovery validates checkpoint membership and does not call behavior
callbacks during playback. Unknown publication or invalid latest evidence is
preserved as uncertainty; the host must reconcile it before continuing.

This profile does not claim power-loss durability, distributed ownership,
general workflow resume, exactly-once external effects or automatic provider
retry. Start with the [`durable_workflow.cpp`](../examples/developer_guide/durable_workflow.cpp)
example and the [`implementation status`](IMPLEMENTATION_STATUS.md) page.
