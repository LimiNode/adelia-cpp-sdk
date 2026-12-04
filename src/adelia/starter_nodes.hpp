#pragma once

#include "standard_nodes.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace adelia::starter_nodes {

/// \brief Outcome of a fixed-rule route lookup.
enum class RouterDisposition { matched, unknown };

/// \brief One deterministic key-to-route mapping owned by a RuleRouter.
struct RouterRule {
    std::string key; ///< Bounded input key compared by exact bytes.
    std::string route; ///< Bounded caller-defined branch label.
};

/// \brief Route lookup evidence; an unknown key is a result, not an exception.
struct RouterDecision {
    RouterDisposition disposition{RouterDisposition::unknown}; ///< Match or explicit unknown result.
    std::string route; ///< Selected branch label when disposition is matched.
};

/// \brief Bounded pure routing over an explicitly declared closed rule set.
class RuleRouter final {
public:
    /// \brief Build a router, rejecting empty or duplicate keys/routes.
    static Result<RuleRouter> create(std::vector<RouterRule> rules,
                                     standard_nodes::ResourceBounds bounds = {});

    /// \brief Build a router with an explicit rule-count bound.
    static Result<RuleRouter> create(std::vector<RouterRule> rules,
                                     std::size_t max_rules,
                                     standard_nodes::ResourceBounds bounds = {});

    /// \brief Resolve one key without dispatching work or selecting authority.
    Result<RouterDecision> evaluate(std::string_view key) const;

private:
    RuleRouter(std::map<std::string, std::string> routes, std::size_t max_key_bytes)
        : m_routes(std::move(routes)), m_max_key_bytes(max_key_bytes) {}

    std::map<std::string, std::string> m_routes;
    std::size_t m_max_key_bytes;
};

/// \brief Typed, pure predicate evaluation for one bounded application value.
/// \details The predicate chooses a boolean branch only. This helper does not
/// dispatch a graph, retain approval state, authorize an effect or own a
/// scheduler. A caller can bind the result to existing typed adapters and
/// output ports. Predicate exceptions are returned as transition failures.
template <typename Input, typename Predicate,
          typename Callable = std::decay_t<Predicate>,
          std::enable_if_t<std::is_copy_constructible_v<Callable> &&
                           std::is_invocable_r_v<bool, const Callable&, const Input&>, int> = 0>
class PredicateRouter final {
public:
    /// \brief Construct a router around a copyable const-invocable predicate.
    /// \details The factory copies from both temporary and named lvalue
    /// callables. This keeps the owning router independent from the caller's
    /// lifetime while accepting the ordinary C++17 named-callable form.
    /// Null function/member pointers are rejected as invalid arguments.
    /// \details Callable construction failures are returned as code-only
    /// `internal_error` or `transition_rejected` results; they are not thrown.
    static Result<PredicateRouter> create(const Predicate& predicate) {
        try {
            if constexpr (std::is_pointer_v<Callable> ||
                          std::is_member_pointer_v<Callable>) {
                if (predicate == nullptr)
                    return Result<PredicateRouter>::failure(
                        {FailureCode::invalid_argument, {}, false});
            }
            return Result<PredicateRouter>::success(
                PredicateRouter{predicate});
        } catch (const std::bad_alloc&) {
            return Result<PredicateRouter>::failure(
                {FailureCode::internal_error, {}, false});
        } catch (...) {
            return Result<PredicateRouter>::failure(
                {FailureCode::transition_rejected, {}, false});
        }
    }

    /// \brief Evaluate one input without retaining it or performing effects.
    Result<bool> evaluate(const Input& input) const {
        try {
            return Result<bool>::success(std::invoke(m_predicate, input));
        } catch (const std::bad_alloc&) {
            return Result<bool>::failure({FailureCode::internal_error, {}, false});
        } catch (...) {
            return Result<bool>::failure(
                {FailureCode::transition_rejected, {}, false});
        }
    }

private:
    explicit PredicateRouter(const Callable& predicate) : m_predicate(predicate) {}
    Callable m_predicate;
};

/// \brief One explicitly identified and ordered reducer contribution.
struct ReducerInput {
    std::string member; ///< Declared membership identity.
    std::size_t order{0}; ///< Zero-based declared order for this member.
    std::string value; ///< Bounded contribution bytes.
};

/// \brief Reducer result that keeps incomplete and invalid membership distinct.
enum class ReducerDisposition { complete, incomplete, duplicate, unknown_member, out_of_order };

/// \brief Result of one bounded reducer call; accepted counts the validated prefix.
struct ReducerResult {
    ReducerDisposition disposition{ReducerDisposition::incomplete}; ///< Completion or validation disposition.
    std::string value; ///< Reduced value only for a complete result.
    std::size_t accepted{0}; ///< Number of contributions validated before the disposition.
};

using ReducerFunction = std::function<Result<std::string>(const std::vector<std::string>&)>;

/// \brief Pure bounded reduction over one declared membership and order.
class OrderedReducer final {
public:
    /// \brief Build a reducer; this does not create or complete an A8 join.
    static Result<OrderedReducer> create(std::vector<std::string> members,
                                         std::size_t max_items,
                                         ReducerFunction reducer,
                                         standard_nodes::ResourceBounds bounds = {});

    /// \brief Validate membership/order and reduce one bounded contribution batch.
    Result<ReducerResult> reduce(const std::vector<ReducerInput>& inputs) const;

private:
    OrderedReducer(std::vector<std::string> members,
                   std::map<std::string, std::size_t> positions,
                   std::size_t max_items,
                   std::size_t max_value_bytes,
                   ReducerFunction reducer)
        : m_members(std::move(members)), m_positions(std::move(positions)),
          m_max_items(max_items), m_max_value_bytes(max_value_bytes),
          m_reducer(std::move(reducer)) {}

    std::vector<std::string> m_members;
    std::map<std::string, std::size_t> m_positions;
    std::size_t m_max_items;
    std::size_t m_max_value_bytes;
    ReducerFunction m_reducer;
};

/// \brief Host-supplied approval result for one held value.
struct ApprovalDecision {
    std::string request_id; ///< Request identity to which the decision is bound.
    std::uint64_t generation{0}; ///< Request generation fence.
    bool approved{false}; ///< Host-supplied approval bit; not an authority grant.
};

/// \brief One value waiting for an explicit host decision.
struct HoldRequest {
    std::string request_id; ///< Identity of the held value.
    std::uint64_t generation{0}; ///< Generation fence for stale decisions.
    std::string value; ///< Bounded value returned on release.
};

enum class HoldDisposition { pending, released, denied, stale };

/// \brief Result of applying an optional approval to one bounded request.
struct HoldResult {
    HoldDisposition disposition{HoldDisposition::pending}; ///< Pending, released, denied or stale.
    std::string value; ///< Held value only when disposition is released.
};

/// \brief Stateless approval/hold boundary; it never performs an effect.
class HoldGate final {
public:
    /// \brief Build a gate with a positive value bound.
    static Result<HoldGate> create(standard_nodes::ResourceBounds bounds = {});

    /// \brief Return pending, released, denied or stale without retaining input.
    Result<HoldResult> evaluate(const HoldRequest& request,
                                const std::optional<ApprovalDecision>& decision) const;

private:
    explicit HoldGate(std::size_t max_value_bytes) : m_max_value_bytes(max_value_bytes) {}
    std::size_t m_max_value_bytes;
};

enum class RetryCause { transient_failure, permanent_failure, unknown_outcome };
enum class RetryDisposition { retry, exhausted, stopped };

/// \brief Pure retry policy result; it never repeats a provider or physical effect.
struct RetryDecision {
    RetryDisposition disposition{RetryDisposition::stopped}; ///< Pure policy decision.
    std::size_t next_attempt{0}; ///< One-based attempt number for a retry.
    std::uint64_t delay_ticks{0}; ///< Bounded logical delay before a retry decision is used.
};

/// \brief Bounded exponential backoff calculation over recorded outcomes.
class RetryPolicy final {
public:
    /// \brief Build a policy with a finite attempt budget and bounded delay.
    static Result<RetryPolicy> create(std::size_t max_attempts,
                                      std::uint64_t initial_delay_ticks,
                                      std::uint64_t multiplier,
                                      std::uint64_t max_delay_ticks);

    /// \brief Decide whether a recorded outcome permits another local attempt.
    Result<RetryDecision> decide(std::size_t attempt, RetryCause cause) const;

private:
    RetryPolicy(std::size_t max_attempts, std::uint64_t initial_delay_ticks,
                std::uint64_t multiplier, std::uint64_t max_delay_ticks)
        : m_max_attempts(max_attempts), m_initial_delay_ticks(initial_delay_ticks),
          m_multiplier(multiplier), m_max_delay_ticks(max_delay_ticks) {}

    std::uint64_t delay_for(std::size_t attempt) const noexcept;

    std::size_t m_max_attempts;
    std::uint64_t m_initial_delay_ticks;
    std::uint64_t m_multiplier;
    std::uint64_t m_max_delay_ticks;
};

enum class RetrievalDisposition { complete, empty, stale, unavailable };

/// \brief Bounded retrieval request identity and profile.
struct RetrievalRequest {
    std::string request_id; ///< Host request identity.
    std::string profile_revision; ///< Retrieval profile revision identity.
    std::uint64_t frontier{0}; ///< Minimum evidence frontier requested by the host.
    std::size_t max_results{0}; ///< Inclusive item-count bound.
};

/// \brief One ordered retrieval result; it carries evidence, not authority.
struct RetrievalItem {
    std::string item_id; ///< Stable item identity within this response.
    std::size_t rank{0}; ///< Nondecreasing caller-defined rank.
    std::string value; ///< Bounded opaque evidence bytes.
};

/// \brief Retrieval response envelope validated without a storage/provider call.
struct RetrievalResponse {
    std::string request_id; ///< Echoed request identity.
    std::string profile_revision; ///< Echoed retrieval profile revision.
    std::uint64_t frontier{0}; ///< Frontier represented by the response.
    RetrievalDisposition disposition{RetrievalDisposition::unavailable}; ///< Complete, empty, stale or unavailable.
    std::vector<RetrievalItem> items; ///< Ordered bounded items; empty/unavailable responses contain none.
};

/// \brief Validate identity, ordering and bounded result materialization.
Result<RetrievalResponse> validate_retrieval(
    const RetrievalRequest& request, RetrievalResponse response,
    standard_nodes::ResourceBounds bounds = {});

/// \brief One host-owned effect request; this layer never dispatches it.
struct EffectRequest {
    std::string request_id; ///< Host request identity.
    std::string capability; ///< Caller-declared capability label; not authorization.
    std::uint64_t generation{0}; ///< Host binding generation fence.
    std::string payload; ///< Bounded opaque effect request bytes.
};

/// \brief Shape-validation result; it is not authorization or runtime admission.
enum class EffectDisposition {
    shape_valid,
    admitted = shape_valid, // Source-compatible spelling; never an authorization grant.
    stale_generation,
    duplicate
};

/// \brief Result of validating a bounded request batch at the effect boundary.
struct EffectBatchResult {
    EffectDisposition disposition{EffectDisposition::shape_valid}; ///< Shape result only; no admission or authorization.
    /// \brief Number of entries validated before the first returned issue.
    std::size_t accepted{0};
};

/// \brief Validate effect requests without invoking a provider or external system.
Result<EffectBatchResult> validate_effect_batch(
    const std::vector<EffectRequest>& requests, std::uint64_t expected_generation,
    std::size_t max_requests, standard_nodes::ResourceBounds bounds = {});

}  // namespace adelia::starter_nodes
