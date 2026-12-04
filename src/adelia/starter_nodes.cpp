#include "starter_nodes.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <set>
#include <utility>

namespace adelia::starter_nodes {
namespace {

Failure invalid(std::string message) {
    return {FailureCode::invalid_argument, std::move(message), false};
}

Failure budget(std::string message) {
    return {FailureCode::budget_exceeded, std::move(message), false};
}

Failure internal() noexcept {
    // Allocation failures must not allocate another diagnostic.
    return {FailureCode::internal_error, {}, false};
}

std::size_t effective_payload_bound(standard_nodes::ResourceBounds bounds) noexcept {
    return bounds.max_payload_bytes;
}

bool bounded_nonempty(std::string_view value, std::size_t limit) noexcept {
    return !value.empty() && value.size() <= limit;
}

}  // namespace

Result<RuleRouter> RuleRouter::create(std::vector<RouterRule> rules,
                                      standard_nodes::ResourceBounds bounds) {
    const auto max_rules = std::max<std::size_t>(rules.size(), 1U);
    return create(std::move(rules), max_rules, bounds);
}

Result<RuleRouter> RuleRouter::create(std::vector<RouterRule> rules,
                                      std::size_t max_rules,
                                      standard_nodes::ResourceBounds bounds) {
    try {
        const auto limit = effective_payload_bound(bounds);
        if (limit == 0U) return Result<RuleRouter>::failure(invalid("router bound must be positive"));
        if (max_rules == 0U || rules.size() > max_rules)
            return Result<RuleRouter>::failure(budget("router rule count exceeds its bound"));
        std::map<std::string, std::string> routes;
        for (auto& rule : rules) {
            if (!bounded_nonempty(rule.key, limit) || !bounded_nonempty(rule.route, limit))
                return Result<RuleRouter>::failure(invalid("router keys and routes are invalid"));
            if (!routes.emplace(std::move(rule.key), std::move(rule.route)).second)
                return Result<RuleRouter>::failure(invalid("router keys must be unique"));
        }
        if (routes.empty()) return Result<RuleRouter>::failure(invalid("router requires one rule"));
        return Result<RuleRouter>::success(RuleRouter{std::move(routes), limit});
    } catch (const std::bad_alloc&) {
        return Result<RuleRouter>::failure(internal());
    }
}

Result<RouterDecision> RuleRouter::evaluate(std::string_view key) const {
    try {
        if (key.size() > m_max_key_bytes)
            return Result<RouterDecision>::failure(budget("router key exceeds the payload bound"));
        const auto found = m_routes.find(std::string{key});
        if (found == m_routes.end()) return Result<RouterDecision>::success({RouterDisposition::unknown, {}});
        return Result<RouterDecision>::success({RouterDisposition::matched, found->second});
    } catch (const std::bad_alloc&) {
        return Result<RouterDecision>::failure(internal());
    }
}

Result<OrderedReducer> OrderedReducer::create(std::vector<std::string> members,
                                               std::size_t max_items,
                                               ReducerFunction reducer,
                                               standard_nodes::ResourceBounds bounds) {
    try {
        const auto limit = effective_payload_bound(bounds);
        if (limit == 0U || max_items == 0U)
            return Result<OrderedReducer>::failure(invalid("reducer bounds must be positive"));
        if (members.empty() || members.size() > max_items)
            return Result<OrderedReducer>::failure(invalid("reducer membership exceeds its item budget"));
        if (!reducer) return Result<OrderedReducer>::failure(invalid("reducer function is empty"));
        std::map<std::string, std::size_t> positions;
        for (std::size_t index = 0; index < members.size(); ++index) {
            if (!bounded_nonempty(members[index], limit))
                return Result<OrderedReducer>::failure(invalid("reducer member is invalid"));
            if (!positions.emplace(members[index], index).second)
                return Result<OrderedReducer>::failure(invalid("reducer members must be unique"));
        }
        return Result<OrderedReducer>::success(OrderedReducer{
            std::move(members), std::move(positions), max_items, limit, std::move(reducer)});
    } catch (const std::bad_alloc&) {
        return Result<OrderedReducer>::failure(internal());
    }
}

Result<ReducerResult> OrderedReducer::reduce(const std::vector<ReducerInput>& inputs) const {
    try {
        if (inputs.size() > m_max_items)
            return Result<ReducerResult>::failure(budget("reducer input count exceeds its bound"));
        std::vector<std::string> values(m_members.size());
        std::vector<bool> seen(m_members.size(), false);
        std::size_t accepted = 0;
        for (const auto& input : inputs) {
            if (!bounded_nonempty(input.member, m_max_value_bytes) ||
                input.value.size() > m_max_value_bytes)
                return Result<ReducerResult>::failure(budget("reducer input exceeds its bound"));
            const auto found = m_positions.find(input.member);
            if (found == m_positions.end())
                return Result<ReducerResult>::success({ReducerDisposition::unknown_member, {}, accepted});
            const auto position = found->second;
            if (seen[position])
                return Result<ReducerResult>::success({ReducerDisposition::duplicate, {}, accepted});
            if (input.order != position)
                return Result<ReducerResult>::success({ReducerDisposition::out_of_order, {}, accepted});
            values[position] = input.value;
            seen[position] = true;
            ++accepted;
        }
        if (accepted != m_members.size())
            return Result<ReducerResult>::success({ReducerDisposition::incomplete, {}, accepted});
        auto reduced = m_reducer(values);
        if (!reduced) return Result<ReducerResult>::failure(reduced.error());
        if (reduced.value().size() > m_max_value_bytes)
            return Result<ReducerResult>::failure(budget("reducer output exceeds its bound"));
        return Result<ReducerResult>::success(
            {ReducerDisposition::complete, reduced.take_value(), accepted});
    } catch (const std::bad_alloc&) {
        return Result<ReducerResult>::failure(internal());
    } catch (...) {
        return Result<ReducerResult>::failure(
            {FailureCode::transition_rejected, {}, false});
    }
}

Result<HoldGate> HoldGate::create(standard_nodes::ResourceBounds bounds) {
    const auto limit = effective_payload_bound(bounds);
    if (limit == 0U) return Result<HoldGate>::failure(invalid("hold bound must be positive"));
    return Result<HoldGate>::success(HoldGate{limit});
}

Result<HoldResult> HoldGate::evaluate(const HoldRequest& request,
                                      const std::optional<ApprovalDecision>& decision) const {
    try {
        if (!bounded_nonempty(request.request_id, m_max_value_bytes) || request.generation == 0U)
            return Result<HoldResult>::failure(invalid("hold request identity is invalid"));
        if (request.value.size() > m_max_value_bytes)
            return Result<HoldResult>::failure(budget("held value exceeds its bound"));
        if (!decision) return Result<HoldResult>::success({HoldDisposition::pending, {}});
        if (!bounded_nonempty(decision->request_id, m_max_value_bytes))
            return Result<HoldResult>::failure(invalid("approval identity is invalid"));
        if (decision->request_id != request.request_id || decision->generation != request.generation)
            return Result<HoldResult>::success({HoldDisposition::stale, {}});
        if (!decision->approved) return Result<HoldResult>::success({HoldDisposition::denied, {}});
        return Result<HoldResult>::success({HoldDisposition::released, request.value});
    } catch (const std::bad_alloc&) {
        return Result<HoldResult>::failure(internal());
    }
}

Result<RetryPolicy> RetryPolicy::create(std::size_t max_attempts,
                                        std::uint64_t initial_delay_ticks,
                                        std::uint64_t multiplier,
                                        std::uint64_t max_delay_ticks) {
    if (max_attempts == 0U || multiplier == 0U)
        return Result<RetryPolicy>::failure(invalid("retry policy bounds are invalid"));
    if (initial_delay_ticks > max_delay_ticks)
        return Result<RetryPolicy>::failure(invalid("retry initial delay exceeds its bound"));
    return Result<RetryPolicy>::success(
        RetryPolicy{max_attempts, initial_delay_ticks, multiplier, max_delay_ticks});
}

std::uint64_t RetryPolicy::delay_for(std::size_t attempt) const noexcept {
    if (m_initial_delay_ticks == 0U || m_max_delay_ticks == 0U) return 0U;
    if (m_multiplier == 1U) return m_initial_delay_ticks;
    auto delay = m_initial_delay_ticks;
    for (std::size_t index = 1; index < attempt && delay < m_max_delay_ticks; ++index) {
        if (delay > m_max_delay_ticks / m_multiplier) return m_max_delay_ticks;
        delay *= m_multiplier;
    }
    return std::min(delay, m_max_delay_ticks);
}

Result<RetryDecision> RetryPolicy::decide(std::size_t attempt, RetryCause cause) const {
    if (attempt == 0U) return Result<RetryDecision>::failure(invalid("retry attempt is one-based"));
    if (cause != RetryCause::transient_failure)
        return Result<RetryDecision>::success({RetryDisposition::stopped, attempt, 0U});
    if (attempt >= m_max_attempts)
        return Result<RetryDecision>::success({RetryDisposition::exhausted, attempt, 0U});
    return Result<RetryDecision>::success(
        {RetryDisposition::retry, attempt + 1U, delay_for(attempt)});
}

Result<RetrievalResponse> validate_retrieval(const RetrievalRequest& request,
                                             RetrievalResponse response,
                                             standard_nodes::ResourceBounds bounds) {
    try {
        const auto limit = effective_payload_bound(bounds);
        if (limit == 0U || request.max_results == 0U)
            return Result<RetrievalResponse>::failure(invalid("retrieval bounds are invalid"));
        if (!bounded_nonempty(request.request_id, limit) ||
            !bounded_nonempty(request.profile_revision, limit))
            return Result<RetrievalResponse>::failure(invalid("retrieval request identity is invalid"));
        if (!bounded_nonempty(response.request_id, limit) ||
            !bounded_nonempty(response.profile_revision, limit) ||
            response.request_id != request.request_id ||
            response.profile_revision != request.profile_revision)
            return Result<RetrievalResponse>::failure(invalid("retrieval response identity is invalid"));
        if (response.items.size() > request.max_results)
            return Result<RetrievalResponse>::failure(budget("retrieval result count exceeds its bound"));
        switch (response.disposition) {
        case RetrievalDisposition::complete:
        case RetrievalDisposition::empty:
        case RetrievalDisposition::stale:
        case RetrievalDisposition::unavailable:
            break;
        default:
            return Result<RetrievalResponse>::failure(
                invalid("retrieval disposition is invalid"));
        }
        if (response.disposition == RetrievalDisposition::empty && !response.items.empty())
            return Result<RetrievalResponse>::failure(
                invalid("empty retrieval response must not contain items"));
        if (response.disposition == RetrievalDisposition::unavailable && !response.items.empty())
            return Result<RetrievalResponse>::failure(
                invalid("unavailable retrieval response must not contain items"));
        if (response.frontier < request.frontier)
            response.disposition = RetrievalDisposition::stale;
        std::set<std::string> ids;
        std::size_t previous_rank = 0;
        bool first = true;
        for (const auto& item : response.items) {
            if (!bounded_nonempty(item.item_id, limit) || item.value.size() > limit)
                return Result<RetrievalResponse>::failure(invalid("retrieval item is invalid"));
            if (!ids.emplace(item.item_id).second)
                return Result<RetrievalResponse>::failure(invalid("retrieval item ids must be unique"));
            if (!first && item.rank < previous_rank)
                return Result<RetrievalResponse>::failure(invalid("retrieval ranks must be ordered"));
            previous_rank = item.rank;
            first = false;
        }
        if (response.items.empty() && response.disposition == RetrievalDisposition::complete)
            response.disposition = RetrievalDisposition::empty;
        return Result<RetrievalResponse>::success(std::move(response));
    } catch (const std::bad_alloc&) {
        return Result<RetrievalResponse>::failure(internal());
    }
}

Result<EffectBatchResult> validate_effect_batch(
    const std::vector<EffectRequest>& requests, std::uint64_t expected_generation,
    std::size_t max_requests, standard_nodes::ResourceBounds bounds) {
    try {
        const auto limit = effective_payload_bound(bounds);
        if (limit == 0U || max_requests == 0U)
            return Result<EffectBatchResult>::failure(invalid("effect boundary bounds are invalid"));
        if (requests.size() > max_requests)
            return Result<EffectBatchResult>::failure(budget("effect request count exceeds its bound"));
        std::set<std::string> ids;
        std::size_t accepted = 0;
        for (const auto& request : requests) {
            if (!bounded_nonempty(request.request_id, limit) ||
                !bounded_nonempty(request.capability, limit) || request.generation == 0U)
                return Result<EffectBatchResult>::failure(invalid("effect request identity is invalid"));
            if (request.payload.size() > limit)
                return Result<EffectBatchResult>::failure(budget("effect payload exceeds its bound"));
            if (!ids.emplace(request.request_id).second)
                return Result<EffectBatchResult>::success({EffectDisposition::duplicate, accepted});
            if (request.generation != expected_generation)
                return Result<EffectBatchResult>::success({EffectDisposition::stale_generation, accepted});
            ++accepted;
        }
        return Result<EffectBatchResult>::success({EffectDisposition::shape_valid, accepted});
    } catch (const std::bad_alloc&) {
        return Result<EffectBatchResult>::failure(internal());
    }
}

}  // namespace adelia::starter_nodes
