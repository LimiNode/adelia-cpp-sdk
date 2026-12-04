#include "checkpoint_codec.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <utility>

namespace adelia::workflow {
namespace {

struct InvalidCheckpoint { const char* message; };

class Writer {
public:
    explicit Writer(FixedPlanCheckpointLimits limits) : m_limits(limits), m_remaining(limits.max_collection_items) {}

    void token(std::string_view value, std::size_t bound) {
        if (value.size() > bound) throw InvalidCheckpoint{"checkpoint field exceeds byte limit"};
        std::array<char, 32> prefix{};
        const auto converted = std::to_chars(prefix.data(), prefix.data() + prefix.size(), value.size());
        const auto size = static_cast<std::size_t>(converted.ptr - prefix.data());
        if (m_bytes.size() > m_limits.max_bytes || size + 1 > m_limits.max_bytes - m_bytes.size() ||
            value.size() > m_limits.max_bytes - m_bytes.size() - size - 1) {
            throw InvalidCheckpoint{"checkpoint exceeds total byte limit"};
        }
        m_bytes.append(prefix.data(), size);
        m_bytes.push_back(':');
        if (!value.empty()) m_bytes.append(value.data(), value.size());
    }
    void text(const std::string& value) { token(value, m_limits.max_string_bytes); }
    template <typename Integer>
    void integer(Integer value) {
        std::array<char, 32> buffer{};
        const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        token({buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data())}, buffer.size());
    }
    template <typename Tag> void id(const StrongId<Tag>& value) { text(value.value()); }
    template <typename Enum> void enumeration(Enum value, unsigned maximum) {
        const auto encoded = static_cast<unsigned>(value);
        if (encoded > maximum) throw InvalidCheckpoint{"unknown checkpoint enum"};
        integer(encoded);
    }
    template <typename T, typename Function>
    void items(const std::vector<T>& values, std::size_t bound, Function function) {
        if (values.size() > bound) {
            throw InvalidCheckpoint{"checkpoint collection exceeds count limit"};
        }
        consume(values.size());
        integer(values.size());
        for (const auto& item : values) function(item);
    }
    void consume(std::size_t count) {
        if (count > m_remaining) throw InvalidCheckpoint{"checkpoint aggregate collection limit"};
        m_remaining -= count;
    }
    template <typename T, typename Function>
    void optional(const std::optional<T>& value, Function function) {
        integer(value ? 1U : 0U);
        if (value) function(*value);
    }
    std::string take() && { return std::move(m_bytes); }
    FixedPlanCheckpointLimits limits() const { return m_limits; }

private:
    FixedPlanCheckpointLimits m_limits;
    std::size_t m_remaining;
    std::string m_bytes;
};

class Reader {
public:
    Reader(std::string_view bytes, FixedPlanCheckpointLimits limits)
        : m_bytes(bytes), m_limits(limits), m_remaining(limits.max_collection_items) {
        if (bytes.size() > limits.max_bytes) throw InvalidCheckpoint{"checkpoint exceeds total byte limit"};
    }
    std::string_view token(std::size_t bound) {
        const auto colon = m_bytes.find(':');
        if (colon == std::string_view::npos || colon == 0 || colon > 20) {
            throw InvalidCheckpoint{"invalid checkpoint token framing"};
        }
        std::size_t length{};
        parse(m_bytes.substr(0, colon), length);
        m_bytes.remove_prefix(colon + 1);
        if (length > bound || length > m_bytes.size()) {
            throw InvalidCheckpoint{"truncated or oversized checkpoint field"};
        }
        const auto value = m_bytes.substr(0, length);
        m_bytes.remove_prefix(length);
        return value;
    }
    void text(std::string& value) { value = std::string{token(m_limits.max_string_bytes)}; }
    template <typename Integer> void integer(Integer& value) { parse(token(32), value); }
    template <typename Tag> void id(StrongId<Tag>& value) {
        value = StrongId<Tag>{std::string{token(m_limits.max_string_bytes)}};
    }
    template <typename Enum> void enumeration(Enum& value, unsigned maximum) {
        unsigned encoded{};
        integer(encoded);
        if (encoded > maximum) throw InvalidCheckpoint{"unknown checkpoint enum"};
        value = static_cast<Enum>(encoded);
    }
    template <typename T, typename Function>
    void items(std::vector<T>& values, std::size_t bound, Function function) {
        std::size_t count{};
        integer(count);
        // Every item has at least one framed token. Refuse impossible counts
        // before allocating a vector from attacker-controlled length metadata.
        if (count > bound || count > m_remaining || count > m_bytes.size() / 2) {
            throw InvalidCheckpoint{"checkpoint collection exceeds count limit"};
        }
        m_remaining -= count;
        values.resize(count);
        for (auto& item : values) function(item);
    }
    void consume(std::size_t count) {
        if (count > m_remaining) throw InvalidCheckpoint{"checkpoint aggregate collection limit"};
        m_remaining -= count;
    }
    template <typename T, typename Function>
    void optional(std::optional<T>& value, Function function) {
        unsigned present{};
        integer(present);
        if (present > 1) throw InvalidCheckpoint{"invalid checkpoint optional tag"};
        if (present) { value.emplace(); function(*value); }
        else value.reset();
    }
    void finish() const {
        if (!m_bytes.empty()) throw InvalidCheckpoint{"trailing checkpoint bytes"};
    }
    FixedPlanCheckpointLimits limits() const { return m_limits; }

private:
    template <typename Integer> static void parse(std::string_view bytes, Integer& value) {
        const auto result = std::from_chars(bytes.data(), bytes.data() + bytes.size(), value);
        std::array<char, 32> canonical{};
        if (result.ec != std::errc{} || result.ptr != bytes.data() + bytes.size()) {
            throw InvalidCheckpoint{"invalid checkpoint integer"};
        }
        const auto encoded = std::to_chars(canonical.data(), canonical.data() + canonical.size(), value);
        if (bytes != std::string_view{canonical.data(), static_cast<std::size_t>(encoded.ptr - canonical.data())}) {
            throw InvalidCheckpoint{"noncanonical checkpoint integer"};
        }
    }
    std::string_view m_bytes;
    FixedPlanCheckpointLimits m_limits;
    std::size_t m_remaining;
};

template <typename IO, typename Ref> void plan_ref_fields(IO& io, Ref& ref) {
    io.id(ref.run_id);
    io.id(ref.plan_id);
    io.integer(ref.revision);
}

template <typename IO, typename Ref> void frontier_fields(IO& io, Ref& ref) {
    io.id(ref.run_id);
    plan_ref_fields(io, ref.plan_ref);
    io.integer(ref.revision);
}

template <typename IO, typename Attempt> void attempt_fields(IO& io, Attempt& attempt) {
    io.id(attempt.id);
    io.id(attempt.work_id);
    plan_ref_fields(io, attempt.plan_ref);
    frontier_fields(io, attempt.admitted_at);
}

template <typename IO, typename State> void state_fields(IO& io, State& state) {
    io.id(state.work_id);
    io.enumeration(state.disposition, static_cast<unsigned>(LocalWorkDisposition::Unknown));
    io.optional(state.current_attempt, [&](auto& attempt) { attempt_fields(io, attempt); });
    io.items(state.blocking_dependencies, io.limits().max_work_items,
             [&](auto& id) { io.id(id); });
}

template <typename IO, typename Bounds> void bounds_fields(IO& io, Bounds& bounds) {
    io.integer(bounds.max_committed_records);
    io.integer(bounds.max_wakeups);
    io.integer(bounds.max_identity_history);
    io.integer(bounds.max_work_items);
    io.integer(bounds.max_dependency_edges);
    io.integer(bounds.max_retained_projection_bytes);
    io.integer(bounds.max_cumulative_projection_bytes);
}

template <typename IO, typename Record> void record_fields(IO& io, Record& record) {
    io.integer(record.sequence);
    io.enumeration(record.kind, static_cast<unsigned>(CoordinatorTransitionKind::ResolveWork));
    plan_ref_fields(io, record.predecessor_plan_ref);
    frontier_fields(io, record.predecessor_frontier_ref);
    plan_ref_fields(io, record.successor_plan_ref);
    frontier_fields(io, record.successor_frontier_ref);
    io.items(record.successor_states, io.limits().max_work_items,
             [&](auto& state) { state_fields(io, state); });
    io.optional(record.attempt, [&](auto& attempt) { attempt_fields(io, attempt); });
    io.optional(record.resolution, [&](auto& resolution) {
        io.enumeration(resolution, static_cast<unsigned>(LocalWorkResolution::Unknown));
    });
    io.optional(record.work_id, [&](auto& id) { io.id(id); });
    io.integer(record.retained_projection_bytes);
    io.integer(record.cumulative_projection_bytes);
}

void set_fixed_shape(CoordinatorTransitionRecord& record, const ExecutionPlanRevision& plan) {
    record.successor_plan_canonical_bytes = plan.canonical_bytes();
    record.successor_definition_ref = plan.definition_ref();
    record.successor_predecessor_plan_ref = plan.predecessor_plan_ref();
    record.successor_plan_basis_frontier_ref = plan.basis_frontier_ref();
    record.successor_entry_work = plan.entry_work();
    record.successor_terminal_work = plan.terminal_work();
    record.successor_cycle_constraints = plan.cycle_constraints();
    record.successor_work = plan.work();
    record.successor_dependencies = plan.dependencies();
}

template <typename T, typename Equal>
bool same_items(const std::vector<T>& lhs, const std::vector<T>& rhs, Equal equal) {
    return lhs.size() == rhs.size() && std::equal(lhs.begin(), lhs.end(), rhs.begin(), equal);
}

bool has_fixed_shape(const CoordinatorTransitionRecord& record, const ExecutionPlanRevision& plan) {
    return record.successor_plan_canonical_bytes == plan.canonical_bytes() &&
           record.successor_definition_ref == plan.definition_ref() &&
           record.successor_predecessor_plan_ref == plan.predecessor_plan_ref() &&
           record.successor_plan_basis_frontier_ref == plan.basis_frontier_ref() &&
           record.successor_entry_work == plan.entry_work() &&
           record.successor_terminal_work == plan.terminal_work() &&
           same_items(record.successor_work, plan.work(), [](const auto& a, const auto& b) {
               return a.id == b.id && a.definition_node == b.definition_node && a.required == b.required;
           }) &&
           same_items(record.successor_dependencies, plan.dependencies(), [](const auto& a, const auto& b) {
               return a.id == b.id && a.predecessor == b.predecessor && a.successor == b.successor;
           }) &&
           same_items(record.successor_cycle_constraints, plan.cycle_constraints(), [](const auto& a, const auto& b) {
               return a.id == b.id && a.members == b.members && a.maximum_iterations == b.maximum_iterations;
           }) && record.successor_wakeups.empty() && !record.wakeup_obligation &&
           !record.wakeup_obligation_id && !record.wakeup_generation && !record.plan_admission &&
           !record.wakeup_delivery_id;
}

std::size_t fixed_shape_items(const ExecutionPlanRevision& plan) {
    std::size_t items = 0;
    const auto add = [&](std::size_t count) {
        if (count > std::numeric_limits<std::size_t>::max() - items) {
            throw InvalidCheckpoint{"checkpoint collection arithmetic overflow"};
        }
        items += count;
    };
    add(plan.work().size());
    add(plan.dependencies().size());
    add(plan.entry_work().size());
    add(plan.terminal_work().size());
    add(plan.cycle_constraints().size());
    for (const auto& cycle : plan.cycle_constraints()) add(cycle.members.size());
    return items;
}

void validate_checkpoint(const ExecutionPlanRevision& plan,
                         const FixedPlanCoordinatorCheckpoint& checkpoint,
                         FixedPlanCheckpointLimits limits) {
    if (plan.ref().revision != 0 || plan.predecessor_plan_ref() ||
        plan.basis_frontier_ref().revision != 0) {
        throw InvalidCheckpoint{"fixed-plan recovery requires a fresh revision-zero initial plan"};
    }
    if (plan.canonical_bytes().size() > limits.max_plan_bytes ||
        plan.work().size() > limits.max_work_items ||
        plan.dependencies().size() > limits.max_dependency_edges ||
        checkpoint.records.size() > limits.max_records ||
        checkpoint.records.size() > checkpoint.bounds.max_committed_records ||
        plan.work().size() > checkpoint.bounds.max_work_items ||
        plan.dependencies().size() > checkpoint.bounds.max_dependency_edges) {
        throw InvalidCheckpoint{"fixed-plan checkpoint exceeds count or plan bounds"};
    }
    if (plan.canonical_bytes().empty() ||
        checkpoint.records.size() > limits.max_plan_copy_bytes / plan.canonical_bytes().size()) {
        throw InvalidCheckpoint{"reconstructed plan copies exceed byte limit"};
    }
    auto remaining_items = limits.max_collection_items;
    const auto consume = [&](std::size_t count) {
        if (count > remaining_items) throw InvalidCheckpoint{"checkpoint aggregate collection limit"};
        remaining_items -= count;
    };
    consume(checkpoint.records.size());
    const auto static_items = fixed_shape_items(plan);
    auto cumulative = checkpoint.initial_projection_bytes;
    if (cumulative == 0 || cumulative > checkpoint.bounds.max_retained_projection_bytes ||
        cumulative > checkpoint.bounds.max_cumulative_projection_bytes) {
        throw InvalidCheckpoint{"invalid initial projection charge"};
    }
    for (const auto& record : checkpoint.records) {
        consume(static_items);
        if (record.successor_states.size() > limits.max_work_items) {
            throw InvalidCheckpoint{"checkpoint state count exceeds limit"};
        }
        consume(record.successor_states.size());
        for (const auto& state : record.successor_states) {
            if (state.blocking_dependencies.size() > limits.max_work_items) {
                throw InvalidCheckpoint{"checkpoint blocking-dependency count exceeds limit"};
            }
            consume(state.blocking_dependencies.size());
        }
        if ((record.kind != CoordinatorTransitionKind::BeginWork &&
             record.kind != CoordinatorTransitionKind::ResolveWork) || !has_fixed_shape(record, plan)) {
            throw InvalidCheckpoint{"unsupported fixed-plan record or changed static plan shape"};
        }
        const auto retained = record.retained_projection_bytes;
        if (retained == 0 || retained > checkpoint.bounds.max_retained_projection_bytes ||
            retained > std::numeric_limits<std::size_t>::max() - cumulative) {
            throw InvalidCheckpoint{"invalid retained projection charge"};
        }
        cumulative += retained;
        if (record.cumulative_projection_bytes != cumulative ||
            cumulative > checkpoint.bounds.max_cumulative_projection_bytes) {
            throw InvalidCheckpoint{"inconsistent cumulative projection charge"};
        }
    }
    const auto replayed = LocalWorkflowCoordinator::replay(plan, checkpoint.records);
    if (!replayed) throw InvalidCheckpoint{"native coordinator replay rejected fixed-plan history"};
}

std::string record_bytes(const CoordinatorTransitionRecord& record,
                         const FixedPlanCheckpointLimits& limits) {
    Writer writer{limits};
    record_fields(writer, record);
    return std::move(writer).take();
}

}  // namespace

Result<std::string> encode_fixed_plan_checkpoint(
    const ExecutionPlanRevision& initial_plan,
    const FixedPlanCoordinatorCheckpoint& checkpoint,
    FixedPlanCheckpointLimits limits) {
    try {
        Writer writer{limits};
        writer.token("adelia.fixed-plan-coordinator", 64);
        writer.integer(1U);
        writer.token(initial_plan.canonical_bytes(), limits.max_plan_bytes);
        bounds_fields(writer, checkpoint.bounds);
        writer.integer(checkpoint.initial_projection_bytes);
        const auto static_items = fixed_shape_items(initial_plan);
        writer.items(checkpoint.records, limits.max_records, [&](const auto& record) {
            writer.consume(static_items);
            record_fields(writer, record);
        });
        validate_checkpoint(initial_plan, checkpoint, limits);
        return Result<std::string>::success(std::move(writer).take());
    } catch (const InvalidCheckpoint& error) {
        return Result<std::string>::failure({FailureCode::validation_failed, error.message, false});
    }
}

Result<FixedPlanCoordinatorCheckpoint> decode_fixed_plan_checkpoint(
    std::string_view bytes, const ExecutionPlanRevision& initial_plan, FixedPlanCheckpointLimits limits) {
    try {
        Reader reader{bytes, limits};
        if (reader.token(64) != "adelia.fixed-plan-coordinator") {
            throw InvalidCheckpoint{"unknown fixed-plan checkpoint profile"};
        }
        unsigned version{};
        reader.integer(version);
        if (version != 1) throw InvalidCheckpoint{"unsupported fixed-plan checkpoint revision"};
        if (reader.token(limits.max_plan_bytes) != initial_plan.canonical_bytes()) {
            throw InvalidCheckpoint{"fixed-plan checkpoint belongs to a different initial plan"};
        }
        FixedPlanCoordinatorCheckpoint checkpoint;
        bounds_fields(reader, checkpoint.bounds);
        reader.integer(checkpoint.initial_projection_bytes);
        auto remaining_plan_bytes = limits.max_plan_copy_bytes;
        const auto static_items = fixed_shape_items(initial_plan);
        reader.items(checkpoint.records, limits.max_records, [&](auto& record) {
            record_fields(reader, record);
            reader.consume(static_items);
            if (initial_plan.canonical_bytes().size() > remaining_plan_bytes) {
                throw InvalidCheckpoint{"reconstructed plan copies exceed byte limit"};
            }
            remaining_plan_bytes -= initial_plan.canonical_bytes().size();
            set_fixed_shape(record, initial_plan);
        });
        reader.finish();
        validate_checkpoint(initial_plan, checkpoint, limits);
        return Result<FixedPlanCoordinatorCheckpoint>::success(std::move(checkpoint));
    } catch (const InvalidCheckpoint& error) {
        return Result<FixedPlanCoordinatorCheckpoint>::failure(
            {FailureCode::validation_failed, error.message, false});
    }
}

Result<FixedPlanCoordinatorCheckpoint> LocalWorkflowCoordinator::checkpoint_fixed_plan(
    FixedPlanCheckpointLimits limits) const {
    if (m_invalid_initial_plan || m_uncertain_record) {
        return Result<FixedPlanCoordinatorCheckpoint>::failure(
            {FailureCode::validation_failed, "invalid or uncertain coordinator cannot checkpoint", false});
    }
    FixedPlanCoordinatorCheckpoint checkpoint{m_bounds, m_initial_projection_bytes, m_records};
    try {
        validate_checkpoint(current_plan(), checkpoint, limits);
        return Result<FixedPlanCoordinatorCheckpoint>::success(std::move(checkpoint));
    } catch (const InvalidCheckpoint& error) {
        return Result<FixedPlanCoordinatorCheckpoint>::failure(
            {FailureCode::validation_failed, error.message, false});
    }
}

Result<std::unique_ptr<LocalWorkflowCoordinator>> LocalWorkflowCoordinator::recover_fixed_plan(
    ExecutionPlanRevision initial_plan, const FixedPlanCoordinatorCheckpoint& checkpoint,
    CoordinatorPublicationBoundary& publication, FixedPlanCheckpointLimits limits) {
    using RecoveryResult = Result<std::unique_ptr<LocalWorkflowCoordinator>>;
    try {
        // Bound even caller-constructed checkpoint material before native replay
        // or reconstruction can copy its dynamic fields.
        const auto bounded = encode_fixed_plan_checkpoint(initial_plan, checkpoint, limits);
        if (!bounded) return RecoveryResult::failure(bounded.error());
        struct VerificationBoundary final : CoordinatorPublicationBoundary {
            const CoordinatorTransitionRecord* expected{nullptr};
            FixedPlanCheckpointLimits limits{};
            CoordinatorPublicationResult publish(const CoordinatorTransitionRecord& candidate) override {
                if (!expected || record_bytes(candidate, limits) != record_bytes(*expected, limits)) {
                    return {CoordinatorPublicationDisposition::Failed, "re-derived fixed-plan record differs"};
                }
                return {CoordinatorPublicationDisposition::Committed, {}};
            }
        } verification;
        verification.limits = limits;
        auto recovered = std::make_unique<LocalWorkflowCoordinator>(
            std::move(initial_plan), verification, checkpoint.bounds);
        if (recovered->m_invalid_initial_plan ||
            recovered->m_initial_projection_bytes > checkpoint.initial_projection_bytes) {
            throw InvalidCheckpoint{"saved initial charge is below current accounting estimate"};
        }
        recovered->m_initial_projection_bytes = checkpoint.initial_projection_bytes;
        recovered->m_retained_projection_bytes = checkpoint.initial_projection_bytes;
        recovered->m_cumulative_projection_bytes = checkpoint.initial_projection_bytes;
        for (const auto& record : checkpoint.records) {
            verification.expected = &record;
            recovered->m_recovery_retained_floor = record.retained_projection_bytes;
            CoordinatorOperationResult operation;
            const auto observed = recovered->observe_preconditions();
            if (record.kind == CoordinatorTransitionKind::BeginWork) {
                if (!record.work_id || !record.attempt) throw InvalidCheckpoint{"missing begin attempt"};
                operation = recovered->begin_work(observed, *record.work_id, record.attempt->id);
            } else {
                if (!record.attempt || !record.resolution) throw InvalidCheckpoint{"missing resolve attempt"};
                operation = recovered->resolve_work(observed, *record.attempt, *record.resolution);
            }
            if (operation.disposition != CoordinatorOperationDisposition::Committed ||
                recovered->m_retained_projection_bytes != record.retained_projection_bytes ||
                recovered->m_cumulative_projection_bytes != record.cumulative_projection_bytes) {
                throw InvalidCheckpoint{"fixed-plan recovery cannot reproduce admitted record/accounting"};
            }
        }
        recovered->m_recovery_retained_floor = 0;
        recovered->m_publication = &publication;
        return RecoveryResult::success(std::move(recovered));
    } catch (const InvalidCheckpoint& error) {
        return RecoveryResult::failure({FailureCode::validation_failed, error.message, false});
    }
}

}  // namespace adelia::workflow
