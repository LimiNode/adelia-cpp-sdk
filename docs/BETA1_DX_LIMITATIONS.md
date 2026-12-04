# Beta.1 DX acceptance boundaries

```text
lifecycle: active
scope: operations
owner: release, SDK and runtime maintainers
last_reviewed: 2026-12-01
review_when: candidate evidence, API compatibility, supported recovery or publication decision changes
related: package-local Quickstart and implementation status
```

This ledger bounds the developer-experience candidate. Exact source, archive,
SDK and test identities belong in its separate acceptance registry; this file
does not grant publication authority. Private beta.1 and public SDK publication
both remain HOLD.

| Boundary | Disposition |
| --- | --- |
| GitHub-hosted CI | PASS requires actual applicable job/step execution attributed to the exact candidate (or a verified identical merge tree). Record results and any candidate-specific maintainer disposition in the external manifest; C1, M5 and M6 exceptions do not transfer. Local execution and technical review are separate evidence. |
| Review independence | Review by an agent who did not author the change is technical review on the same physical host. It is not acceptance on independent hardware. |
| API and ABI | Pre-beta structure/layout and checkpoint-accounting additions require a full consumer rebuild. Mixed C1/new binaries are unsupported. |
| Deterministic callbacks | Host-owned C++ behavior/codec factories must be deterministic and effect-free. They are not sandboxed. A behavior-profile string and a native-valid journal do not prove arbitrary callback computation or consumed payload bytes. |
| Durable session | Fixed graph and initial plan, one serialized host, one InFlight attempt, explicit pure continuation and atomic paired D1 cuts only. Reopen checks exact historical batch membership and cross-cut state/revision consistency without invoking callbacks. These checks do not authenticate a completely replaced journal or prove arbitrary callback semantics. |
| Host pending work | `advance_time_to` changes the exclusively bound ManualClock; `run_pending` drains already admitted runtime work. Neither creates a scheduler. Rich reports preserve StepLimit progress for explicit continuation; legacy `deliver` instead fails and stops on exhausted step budget. |
| D1 deployment/recovery | Process restart after successful local flush is covered. No power-loss durability, distributed recovery, compaction/retention, general workflow Resume, exactly-once effects or automatic external retry is claimed. Unknown publication freezes owners until verified reopen; invalid latest evidence never causes older-cut fallback. |
| Provider examples | Virtual-time HTTP/memory/maintenance queues perform no network request, real database maintenance or physical cancellation. Recorded ingress replay dispatches no provider. |
| Doxygen | Historical C1 inventories remain sealed. The full-source 2026-11-29 inventory recorded 493 undocumented-member warnings; the current public-profile budget records 487 warnings across 47 exported headers after excluding internal `detail` and test-support headers. The budget is an active CMake/CI/release qualification gate; it records the actual Doxygen version and does not claim semantic documentation completeness. |
| Public SDK | Only the explicit reviewed profile is exportable. Test access headers remain source-test support and are excluded from installation. Public history must be checked separately from private ancestry; no public push is authorized. |
| Historical findings/artifacts | Existing C1 dispositions, M5/M6, SDK r2 and raw review evidence retain their original identities and limitations. This focused batch neither reopens a full audit nor silently closes historical findings. |

The non-author review reproduced DX-S01: an initially validly framed Completed
cut could contain a rejected runtime transition. The correction validates its
exact native ingress prefix, clean transition suffix and visible step/delivery
bounds, with digest-valid/native-valid negative fixtures. A separate guide
fixture correction preserves documentation self-test discriminators after the
new navigation and implementation-target additions. Neither changes D0 or D1 v1
bytes. Their qualification remains attached to the original corrected candidates.

## Supported profile and qualification

The supported beta profile is bounded deterministic local execution, the
serialized embedded host, host-owned provider attempts and fixed-plan durable
sessions. The typed/starter APIs, English Quickstart and consumer routes are
implemented. Earlier DX findings are closed within their reviewed scope;
reusable subgraphs remain deferred. Technical qualification does not grant
publication authority.

Use the external release qualification manifest supplied with the selected
artifact for its exact source commit/tree, SDK/profile/exporter digests,
platform results and exceptions. Do not infer identity or fresh execution from
the name `main`. Historical SDK/consumer archives retain their original source
identity even when their mapped payload bytes match a later source tree.

The qualification matrix covers C++17 with GCC, Clang and native MSVC,
CMake 3.20 minimum-version compatibility, Debug/Release, Werror, no-elision
where supported, and the declared sanitizer profiles. For each executed
profile, the external manifest records the exact source commit/tree, compiler
and CMake versions, flags, commands, raw logs and disposition. It records
hosted job/step execution separately from local checks and technical review.

Source builds and SDK export verification do not establish compilation of the
exported SDK. Record the exact SDK archive/profile digests, its own build,
CTest/install, public-header checks and both external consumer modes separately.
Record sanitizer instrumentation, ASAN_OPTIONS/LSAN_OPTIONS, leak enablement
and actual failures explicitly; ordinary ASan/UBSan success does not establish
strict full-core LeakSanitizer acceptance. Historical results retain their
original candidates. A private integration exception neither authorizes release
nor transfers to a changed candidate.
