#pragma once

#include "graph_support.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace guide {

// Application-local fixtures, not an ADELIA provider API or scheduler.
struct RequestBinding {
    std::string request_id;
    std::string scope;
    std::uint64_t generation{1};
};

inline bool same_binding(const RequestBinding& a, const RequestBinding& b) {
    return a.request_id == b.request_id && a.scope == b.scope && a.generation == b.generation;
}

struct PendingRequest {
    RequestBinding binding;
    adelia::LogicalTime deadline;
    bool active{true};
};

template <typename T>
struct ProviderCompletion {
    RequestBinding binding;
    adelia::LogicalTime due;
    T result;
};

template <typename T>
class FakeProviderQueue {
public:
    void enqueue(ProviderCompletion<T> completion) {
        m_pending.push_back(std::move(completion));
        ++m_dispatches;
    }
    std::vector<ProviderCompletion<T>> pop_ready(adelia::LogicalTime now) {
        std::vector<ProviderCompletion<T>> ready;
        for (auto it = m_pending.begin(); it != m_pending.end();) {
            if (it->due <= now) {
                ready.push_back(std::move(*it));
                it = m_pending.erase(it);
            } else {
                ++it;
            }
        }
        return ready;
    }
    std::size_t dispatches() const { return m_dispatches; }
private:
    std::vector<ProviderCompletion<T>> m_pending;
    std::size_t m_dispatches{0};
};

enum class CompletionDisposition { Accepted, NotReady, WrongBinding, LateOrInactive };

template <typename T>
CompletionDisposition accept(PendingRequest& request, const ProviderCompletion<T>& completion,
                             adelia::LogicalTime now) {
    if (!same_binding(request.binding, completion.binding)) return CompletionDisposition::WrongBinding;
    if (!request.active || now >= request.deadline) return CompletionDisposition::LateOrInactive;
    if (now < completion.due) return CompletionDisposition::NotReady;
    request.active = false;
    return CompletionDisposition::Accepted;
}

inline bool timeout(PendingRequest& request, adelia::LogicalTime now) {
    if (!request.active || now < request.deadline) return false;
    request.active = false;
    return true;
}

inline void run_one(TextRuntime& graph, adelia::LogicalTime now) {
    checked(graph.runtime->advance_time_to(now));
    const auto report = graph.runtime->run();
    require(report.processed == 1 && report.committed == 1 && report.rejected == 0,
            "expected exactly one committed ingress");
}

}  // namespace guide
