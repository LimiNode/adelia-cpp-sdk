#include "ir.hpp"

#include "detail/diagnostic_mapping.hpp"

#include "../core/detail/canonical_bytes.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace adelia::workflow {
namespace {

using Diagnostics = std::vector<WorkflowDiagnostic>;

template <typename Id>
bool id_less(const Id& lhs, const Id& rhs) {
    return lhs < rhs;
}

template <typename Id>
void sort_ids(std::vector<Id>& values) {
    std::sort(values.begin(), values.end(), id_less<Id>);
}

void sort_diagnostics(Diagnostics& diagnostics) {
    std::sort(diagnostics.begin(), diagnostics.end(),
              [](const WorkflowDiagnostic& lhs,
                 const WorkflowDiagnostic& rhs) {
                  return std::tie(lhs.code, lhs.subject, lhs.message) <
                         std::tie(rhs.code, rhs.subject, rhs.message);
              });
}

void normalize_definition_graph(WorkflowDefinitionDraft& draft) {
    std::sort(draft.schemas.begin(), draft.schemas.end(),
              [](const SchemaDescriptor& lhs, const SchemaDescriptor& rhs) {
                  return std::tie(lhs.id, lhs.version) <
                         std::tie(rhs.id, rhs.version);
              });
    std::sort(draft.nodes.begin(), draft.nodes.end(),
              [](const WorkflowNodeDescriptor& lhs,
                 const WorkflowNodeDescriptor& rhs) {
                  return std::tie(lhs.id, lhs.kind, lhs.state_schema,
                                  lhs.state_schema_version) <
                         std::tie(rhs.id, rhs.kind, rhs.state_schema,
                                  rhs.state_schema_version);
              });
    std::sort(draft.ports.begin(), draft.ports.end(),
              [](const WorkflowPortDescriptor& lhs,
                 const WorkflowPortDescriptor& rhs) {
                  return std::tie(lhs.id, lhs.node, lhs.direction, lhs.schema,
                                  lhs.schema_version, lhs.required) <
                         std::tie(rhs.id, rhs.node, rhs.direction, rhs.schema,
                                  rhs.schema_version, rhs.required);
              });
    std::sort(draft.links.begin(), draft.links.end(),
              [](const WorkflowLinkRecord& lhs,
                 const WorkflowLinkRecord& rhs) {
                  return std::tie(lhs.id, lhs.source, lhs.destination) <
                         std::tie(rhs.id, rhs.source, rhs.destination);
              });
}

SystemDefinition core_graph_projection(const WorkflowDefinitionDraft& draft) {
    SystemDefinition graph;
    graph.schemas = draft.schemas;
    graph.nodes.reserve(draft.nodes.size());
    for (const auto& node : draft.nodes) {
        graph.nodes.push_back(
            {NodeId{node.id.value()}, node.kind, std::nullopt,
             node.state_schema, node.state_schema_version});
    }
    graph.ports.reserve(draft.ports.size());
    for (const auto& port : draft.ports) {
        graph.ports.push_back(
            {PortId{port.id.value()}, NodeId{port.node.value()}, port.direction,
             port.schema, port.schema_version, port.required, false, false,
             false, false});
    }
    graph.links.reserve(draft.links.size());
    for (const auto& link : draft.links) {
        graph.links.push_back(
            {LinkId{link.id.value()}, PortId{link.source.value()},
             PortId{link.destination.value()}});
    }
    return graph;
}

void normalize_cardinality(
    std::vector<InputCardinalityConstraint>& constraints) {
    std::sort(constraints.begin(), constraints.end(),
              [](const InputCardinalityConstraint& lhs,
                 const InputCardinalityConstraint& rhs) {
                  return std::tie(lhs.port, lhs.minimum, lhs.maximum) <
                         std::tie(rhs.port, rhs.minimum, rhs.maximum);
              });
}

void normalize_definition_cycles(
    std::vector<WorkflowCycleConstraint>& constraints) {
    for (auto& constraint : constraints) {
        sort_ids(constraint.members);
    }
    std::sort(constraints.begin(), constraints.end(),
              [](const WorkflowCycleConstraint& lhs,
                 const WorkflowCycleConstraint& rhs) {
                  return std::tie(lhs.id, lhs.members, lhs.maximum_iterations) <
                         std::tie(rhs.id, rhs.members, rhs.maximum_iterations);
              });
}

void normalize_plan(ExecutionPlanDraft& draft) {
    std::sort(draft.work.begin(), draft.work.end(),
              [](const LogicalWork& lhs, const LogicalWork& rhs) {
                  return std::tie(lhs.id, lhs.definition_node, lhs.required) <
                         std::tie(rhs.id, rhs.definition_node, rhs.required);
              });
    std::sort(draft.dependencies.begin(), draft.dependencies.end(),
              [](const LogicalDependency& lhs, const LogicalDependency& rhs) {
                  return std::tie(lhs.id, lhs.predecessor, lhs.successor) <
                         std::tie(rhs.id, rhs.predecessor, rhs.successor);
              });
    sort_ids(draft.entry_work);
    sort_ids(draft.terminal_work);
    for (auto& constraint : draft.cycle_constraints) {
        sort_ids(constraint.members);
    }
    std::sort(draft.cycle_constraints.begin(), draft.cycle_constraints.end(),
              [](const PlanCycleConstraint& lhs,
                 const PlanCycleConstraint& rhs) {
                  return std::tie(lhs.id, lhs.members, lhs.maximum_iterations) <
                         std::tie(rhs.id, rhs.members, rhs.maximum_iterations);
              });
}

template <typename Id>
void validate_id_list(
    const std::vector<Id>& values,
    const std::unordered_set<Id>& known,
    std::string_view label,
    WorkflowDiagnosticCode missing_code,
    Diagnostics& diagnostics) {
    std::optional<Id> previous;
    for (const auto& value : values) {
        if (value.empty()) {
            diagnostics.push_back({WorkflowDiagnosticCode::empty_id,
                                   std::string{label},
                                   "reference id must not be empty"});
            continue;
        }
        if (previous && *previous == value) {
            diagnostics.push_back({WorkflowDiagnosticCode::duplicate_reference,
                                   std::string{label} + ":" + value.value(),
                                   "duplicate reference"});
        }
        previous = value;
        if (known.find(value) == known.end()) {
            diagnostics.push_back({missing_code,
                                   std::string{label} + ":" + value.value(),
                                   "reference does not resolve"});
        }
    }
}

template <typename Id>
std::vector<std::vector<Id>> strongly_connected_components(
    const std::vector<Id>& nodes,
    const std::map<Id, std::vector<Id>>& adjacency) {
    // Kosaraju's two-pass algorithm keeps traversal state on the heap.  The
    // workflow IR is a static boundary, but input graphs are external data;
    // a long dependency chain must not turn validation into an unbounded call
    // stack.  Adjacency is normalized before this function is called, so the
    // explicit stacks also preserve deterministic traversal.
    std::map<Id, std::vector<Id>> reverse;
    for (const auto& node : nodes) {
        reverse[node];
    }
    for (const auto& entry : adjacency) {
        for (const auto& successor : entry.second) {
            reverse[successor].push_back(entry.first);
        }
    }
    for (auto& entry : reverse) {
        sort_ids(entry.second);
    }

    std::set<Id> visited;
    std::vector<Id> finish_order;
    for (const auto& root : nodes) {
        if (!visited.insert(root).second) {
            continue;
        }
        std::vector<std::pair<Id, std::size_t>> stack{{root, 0}};
        while (!stack.empty()) {
            auto& frame = stack.back();
            const auto adjacent = adjacency.find(frame.first);
            if (adjacent != adjacency.end() &&
                frame.second < adjacent->second.size()) {
                const auto successor = adjacent->second[frame.second++];
                if (visited.insert(successor).second) {
                    stack.emplace_back(successor, 0);
                }
                continue;
            }
            finish_order.push_back(frame.first);
            stack.pop_back();
        }
    }

    visited.clear();
    std::vector<std::vector<Id>> result;
    for (auto it = finish_order.rbegin(); it != finish_order.rend(); ++it) {
        if (!visited.insert(*it).second) {
            continue;
        }
        std::vector<Id> component;
        std::vector<Id> stack{*it};
        while (!stack.empty()) {
            const auto current = stack.back();
            stack.pop_back();
            component.push_back(current);
            const auto adjacent = reverse.find(current);
            if (adjacent == reverse.end()) {
                continue;
            }
            for (const auto& predecessor : adjacent->second) {
                if (visited.insert(predecessor).second) {
                    stack.push_back(predecessor);
                }
            }
        }
        sort_ids(component);
        result.push_back(std::move(component));
    }
    std::sort(result.begin(), result.end());
    return result;
}

template <typename Id>
bool is_cycle_component(
    const std::vector<Id>& component,
    const std::map<Id, std::vector<Id>>& adjacency) {
    if (component.size() > 1) {
        return true;
    }
    if (component.empty()) {
        return false;
    }
    const auto found = adjacency.find(component.front());
    return found != adjacency.end() &&
           std::find(found->second.begin(), found->second.end(),
                     component.front()) != found->second.end();
}

template <typename Id>
std::set<Id> reachable_from(
    const std::vector<Id>& roots,
    const std::map<Id, std::vector<Id>>& adjacency) {
    std::set<Id> reached;
    std::vector<Id> pending(roots.rbegin(), roots.rend());
    while (!pending.empty()) {
        const auto current = pending.back();
        pending.pop_back();
        if (!reached.insert(current).second) {
            continue;
        }
        const auto found = adjacency.find(current);
        if (found == adjacency.end()) {
            continue;
        }
        for (auto it = found->second.rbegin(); it != found->second.rend(); ++it) {
            pending.push_back(*it);
        }
    }
    return reached;
}

template <typename Id>
std::string member_subject(const std::vector<Id>& members) {
    std::string result;
    for (std::size_t index = 0; index < members.size(); ++index) {
        if (index != 0) {
            result.push_back(',');
        }
        result += members[index].value();
    }
    return result;
}

void append_definition_ref(
    detail::CanonicalByteWriter& writer,
    const WorkflowDefinitionRef& ref) {
    writer.append_token(ref.id.value());
    writer.append_integer_token(ref.revision);
}

void append_plan_ref(
    detail::CanonicalByteWriter& writer,
    const ExecutionPlanRef& ref) {
    writer.append_token(ref.run_id.value());
    writer.append_token(ref.plan_id.value());
    writer.append_integer_token(ref.revision);
}

void append_frontier_ref(
    detail::CanonicalByteWriter& writer,
    const ExecutionFrontierRef& ref) {
    writer.append_token(ref.run_id.value());
    append_plan_ref(writer, ref.plan_ref);
    writer.append_integer_token(ref.revision);
}

std::string definition_canonical_bytes(
    const WorkflowDefinitionRef& ref,
    const ValidatedSystemDefinition& graph,
    const std::vector<WorkflowNodeId>& entries,
    const std::vector<WorkflowNodeId>& terminals,
    const std::vector<WorkflowNodeId>& required,
    const std::vector<InputCardinalityConstraint>& cardinality,
    const std::vector<WorkflowCycleConstraint>& cycles) {
    detail::CanonicalByteWriter writer;
    writer.append_token("adelia-workflow-definition-v1");
    append_definition_ref(writer, ref);
    writer.append_token(graph.fingerprint());
    writer.append_integer_token(entries.size());
    for (const auto& value : entries) writer.append_token(value.value());
    writer.append_integer_token(terminals.size());
    for (const auto& value : terminals) writer.append_token(value.value());
    writer.append_integer_token(required.size());
    for (const auto& value : required) writer.append_token(value.value());
    writer.append_integer_token(cardinality.size());
    for (const auto& constraint : cardinality) {
        writer.append_token(constraint.port.value());
        writer.append_integer_token(constraint.minimum);
        writer.append_token(constraint.maximum ? "1" : "0");
        writer.append_integer_token(constraint.maximum.value_or(0));
    }
    writer.append_integer_token(cycles.size());
    for (const auto& constraint : cycles) {
        writer.append_token(constraint.id.value());
        writer.append_integer_token(constraint.maximum_iterations);
        writer.append_integer_token(constraint.members.size());
        for (const auto& member : constraint.members) {
            writer.append_token(member.value());
        }
    }
    return std::move(writer).take();
}

std::string plan_canonical_bytes(const ExecutionPlanDraft& draft) {
    detail::CanonicalByteWriter writer;
    writer.append_token("adelia-execution-plan-revision-v1");
    append_plan_ref(writer, draft.ref);
    append_definition_ref(writer, draft.definition_ref);
    writer.append_token(draft.predecessor_plan_ref ? "1" : "0");
    if (draft.predecessor_plan_ref) {
        append_plan_ref(writer, *draft.predecessor_plan_ref);
    }
    append_frontier_ref(writer, draft.basis_frontier_ref);
    writer.append_integer_token(draft.work.size());
    for (const auto& work : draft.work) {
        writer.append_token(work.id.value());
        writer.append_token(work.definition_node.value());
        writer.append_token(work.required ? "1" : "0");
    }
    writer.append_integer_token(draft.dependencies.size());
    for (const auto& dependency : draft.dependencies) {
        writer.append_token(dependency.id.value());
        writer.append_token(dependency.predecessor.value());
        writer.append_token(dependency.successor.value());
    }
    writer.append_integer_token(draft.entry_work.size());
    for (const auto& value : draft.entry_work) writer.append_token(value.value());
    writer.append_integer_token(draft.terminal_work.size());
    for (const auto& value : draft.terminal_work) writer.append_token(value.value());
    writer.append_integer_token(draft.cycle_constraints.size());
    for (const auto& constraint : draft.cycle_constraints) {
        writer.append_token(constraint.id.value());
        writer.append_integer_token(constraint.maximum_iterations);
        writer.append_integer_token(constraint.members.size());
        for (const auto& member : constraint.members) {
            writer.append_token(member.value());
        }
    }
    return std::move(writer).take();
}

template <typename Constraint, typename Id>
void validate_cycle_constraints(
    const std::vector<Constraint>& constraints,
    const std::unordered_set<Id>& known,
    const std::vector<std::vector<Id>>& components,
    const std::map<Id, std::vector<Id>>& adjacency,
    Diagnostics& diagnostics) {
    std::optional<CycleConstraintId> previous_id;
    std::set<std::vector<Id>> constrained_components;
    for (const auto& constraint : constraints) {
        if (constraint.id.empty()) {
            diagnostics.push_back({WorkflowDiagnosticCode::empty_id, "cycle",
                                   "cycle constraint id must not be empty"});
        }
        if (previous_id && *previous_id == constraint.id) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::duplicate_cycle_constraint,
                 constraint.id.value(), "duplicate cycle constraint id"});
        }
        previous_id = constraint.id;
        if (!constraint.members.empty() &&
            !constrained_components.insert(constraint.members).second) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::duplicate_cycle_component_constraint,
                 member_subject(constraint.members),
                 "cycle component has more than one normative constraint"});
        }
        if (constraint.maximum_iterations == 0 || constraint.members.empty()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::invalid_cycle_constraint,
                 constraint.id.value(),
                 "cycle constraint requires members and a non-zero bound"});
        }
        std::optional<Id> previous_member;
        for (const auto& member : constraint.members) {
            if (member.empty() || known.find(member) == known.end()) {
                diagnostics.push_back(
                    {WorkflowDiagnosticCode::missing_reference,
                     constraint.id.value() + ":" + member.value(),
                     "cycle member does not resolve"});
            }
            if (previous_member && *previous_member == member) {
                diagnostics.push_back(
                    {WorkflowDiagnosticCode::duplicate_reference,
                     constraint.id.value() + ":" + member.value(),
                     "duplicate cycle member"});
            }
            previous_member = member;
        }
        const bool matches_component = std::any_of(
            components.begin(), components.end(), [&](const auto& component) {
                return is_cycle_component(component, adjacency) &&
                       component == constraint.members;
            });
        if (!constraint.members.empty() && !matches_component) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::invalid_cycle_constraint,
                 constraint.id.value(),
                 "cycle members do not name one strongly connected component"});
        }
    }

    for (const auto& component : components) {
        if (!is_cycle_component(component, adjacency)) {
            continue;
        }
        const bool bounded = std::any_of(
            constraints.begin(), constraints.end(), [&](const auto& constraint) {
                return constraint.maximum_iterations != 0 &&
                       constraint.members == component;
            });
        if (!bounded) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::unbounded_cycle,
                 member_subject(component),
                 "strongly connected component lacks an explicit bound"});
        }
    }
}

std::map<WorkflowNodeId, std::vector<WorkflowNodeId>> definition_adjacency(
    const std::vector<WorkflowNodeDescriptor>& nodes,
    const std::vector<WorkflowPortDescriptor>& definition_ports,
    const std::vector<WorkflowLinkRecord>& links) {
    std::unordered_map<WorkflowPortId, const WorkflowPortDescriptor*> ports;
    for (const auto& port : definition_ports) {
        ports.emplace(port.id, &port);
    }
    std::map<WorkflowNodeId, std::vector<WorkflowNodeId>> adjacency;
    for (const auto& node : nodes) {
        adjacency[node.id];
    }
    for (const auto& link : links) {
        const auto source = ports.find(link.source);
        const auto destination = ports.find(link.destination);
        if (source == ports.end() || destination == ports.end()) continue;
        if (source->second->direction != PortDirection::output ||
            destination->second->direction != PortDirection::input) continue;
        adjacency[source->second->node].push_back(destination->second->node);
    }
    for (auto& entry : adjacency) {
        sort_ids(entry.second);
        entry.second.erase(std::unique(entry.second.begin(), entry.second.end()),
                           entry.second.end());
    }
    return adjacency;
}

template <typename Id>
std::map<Id, std::vector<Id>> reverse_adjacency(
    const std::vector<Id>& nodes,
    const std::map<Id, std::vector<Id>>& adjacency) {
    std::map<Id, std::vector<Id>> reversed;
    for (const auto& node : nodes) reversed[node];
    for (const auto& entry : adjacency) {
        for (const auto& successor : entry.second) {
            reversed[successor].push_back(entry.first);
        }
    }
    for (auto& entry : reversed) {
        sort_ids(entry.second);
        entry.second.erase(std::unique(entry.second.begin(), entry.second.end()),
                           entry.second.end());
    }
    return reversed;
}

}  // namespace

namespace ir_detail {

WorkflowDiagnosticCode map_graph_issue_code(GraphIssueCode code) noexcept {
    switch (code) {
        case GraphIssueCode::duplicate_schema:
            return WorkflowDiagnosticCode::duplicate_schema;
        case GraphIssueCode::duplicate_node:
            return WorkflowDiagnosticCode::duplicate_node;
        case GraphIssueCode::duplicate_port:
            return WorkflowDiagnosticCode::duplicate_port;
        case GraphIssueCode::duplicate_link:
            return WorkflowDiagnosticCode::duplicate_link;
        case GraphIssueCode::duplicate_link_endpoint:
            return WorkflowDiagnosticCode::duplicate_link_endpoint;
        case GraphIssueCode::empty_id:
            return WorkflowDiagnosticCode::empty_id;
        case GraphIssueCode::empty_node_kind:
            return WorkflowDiagnosticCode::empty_node_kind;
        case GraphIssueCode::unknown_schema:
            return WorkflowDiagnosticCode::unknown_schema;
        case GraphIssueCode::missing_node:
            return WorkflowDiagnosticCode::missing_node;
        case GraphIssueCode::missing_port:
            return WorkflowDiagnosticCode::missing_port;
        case GraphIssueCode::invalid_port_direction:
            return WorkflowDiagnosticCode::invalid_port_direction;
        case GraphIssueCode::invalid_port_flags:
            return WorkflowDiagnosticCode::invalid_port_flags;
        case GraphIssueCode::direction_mismatch:
            return WorkflowDiagnosticCode::direction_mismatch;
        case GraphIssueCode::schema_mismatch:
            return WorkflowDiagnosticCode::schema_mismatch;
        case GraphIssueCode::ownership_cycle:
            return WorkflowDiagnosticCode::ownership_cycle;
        case GraphIssueCode::required_input_unbound:
            return WorkflowDiagnosticCode::required_input_unbound;
        case GraphIssueCode::external_call_without_timeout:
            return WorkflowDiagnosticCode::external_call_without_timeout;
        case GraphIssueCode::invalid_schema_version:
            return WorkflowDiagnosticCode::invalid_revision;
    }
    // Keep this mapping exhaustive. A malformed or newly-added enum value
    // must remain fail-closed without terminating the embedding process.
    return WorkflowDiagnosticCode::unknown_graph_issue;
}

}  // namespace ir_detail

bool operator==(const WorkflowDefinitionRef& lhs,
                const WorkflowDefinitionRef& rhs) noexcept {
    return lhs.id == rhs.id && lhs.revision == rhs.revision;
}

bool operator!=(const WorkflowDefinitionRef& lhs,
                const WorkflowDefinitionRef& rhs) noexcept {
    return !(lhs == rhs);
}

bool operator<(const WorkflowDefinitionRef& lhs,
               const WorkflowDefinitionRef& rhs) noexcept {
    return std::tie(lhs.id, lhs.revision) < std::tie(rhs.id, rhs.revision);
}

bool operator==(const ExecutionPlanRef& lhs,
                const ExecutionPlanRef& rhs) noexcept {
    return lhs.run_id == rhs.run_id && lhs.plan_id == rhs.plan_id &&
           lhs.revision == rhs.revision;
}

bool operator!=(const ExecutionPlanRef& lhs,
                const ExecutionPlanRef& rhs) noexcept {
    return !(lhs == rhs);
}

bool operator<(const ExecutionPlanRef& lhs,
               const ExecutionPlanRef& rhs) noexcept {
    return std::tie(lhs.run_id, lhs.plan_id, lhs.revision) <
           std::tie(rhs.run_id, rhs.plan_id, rhs.revision);
}

bool operator==(const ExecutionFrontierRef& lhs,
                const ExecutionFrontierRef& rhs) noexcept {
    return lhs.run_id == rhs.run_id && lhs.plan_ref == rhs.plan_ref &&
           lhs.revision == rhs.revision;
}

bool operator!=(const ExecutionFrontierRef& lhs,
                const ExecutionFrontierRef& rhs) noexcept {
    return !(lhs == rhs);
}

bool operator<(const ExecutionFrontierRef& lhs,
               const ExecutionFrontierRef& rhs) noexcept {
    return std::tie(lhs.run_id, lhs.plan_ref, lhs.revision) <
           std::tie(rhs.run_id, rhs.plan_ref, rhs.revision);
}

bool operator==(const WorkflowDiagnostic& lhs,
                const WorkflowDiagnostic& rhs) noexcept {
    return lhs.code == rhs.code && lhs.subject == rhs.subject &&
           lhs.message == rhs.message;
}

bool operator!=(const WorkflowDiagnostic& lhs,
                const WorkflowDiagnostic& rhs) noexcept {
    return !(lhs == rhs);
}

const char* to_string(WorkflowDiagnosticCode code) noexcept {
    switch (code) {
        case WorkflowDiagnosticCode::empty_id: return "empty_id";
        case WorkflowDiagnosticCode::invalid_revision: return "invalid_revision";
        case WorkflowDiagnosticCode::duplicate_schema: return "duplicate_schema";
        case WorkflowDiagnosticCode::duplicate_node: return "duplicate_node";
        case WorkflowDiagnosticCode::duplicate_port: return "duplicate_port";
        case WorkflowDiagnosticCode::duplicate_link: return "duplicate_link";
        case WorkflowDiagnosticCode::duplicate_link_endpoint: return "duplicate_link_endpoint";
        case WorkflowDiagnosticCode::empty_node_kind: return "empty_node_kind";
        case WorkflowDiagnosticCode::unknown_schema: return "unknown_schema";
        case WorkflowDiagnosticCode::missing_node: return "missing_node";
        case WorkflowDiagnosticCode::missing_port: return "missing_port";
        case WorkflowDiagnosticCode::invalid_port_direction: return "invalid_port_direction";
        case WorkflowDiagnosticCode::invalid_port_flags: return "invalid_port_flags";
        case WorkflowDiagnosticCode::direction_mismatch: return "direction_mismatch";
        case WorkflowDiagnosticCode::schema_mismatch: return "schema_mismatch";
        case WorkflowDiagnosticCode::ownership_cycle: return "ownership_cycle";
        case WorkflowDiagnosticCode::required_input_unbound: return "required_input_unbound";
        case WorkflowDiagnosticCode::external_call_without_timeout: return "external_call_without_timeout";
        case WorkflowDiagnosticCode::duplicate_reference: return "duplicate_reference";
        case WorkflowDiagnosticCode::missing_reference: return "missing_reference";
        case WorkflowDiagnosticCode::invalid_cardinality: return "invalid_cardinality";
        case WorkflowDiagnosticCode::cardinality_violation: return "cardinality_violation";
        case WorkflowDiagnosticCode::unreachable_required_node: return "unreachable_required_node";
        case WorkflowDiagnosticCode::no_terminal_path: return "no_terminal_path";
        case WorkflowDiagnosticCode::duplicate_work: return "duplicate_work";
        case WorkflowDiagnosticCode::duplicate_dependency: return "duplicate_dependency";
        case WorkflowDiagnosticCode::duplicate_dependency_endpoint: return "duplicate_dependency_endpoint";
        case WorkflowDiagnosticCode::dependency_not_declared: return "dependency_not_declared";
        case WorkflowDiagnosticCode::duplicate_cycle_constraint: return "duplicate_cycle_constraint";
        case WorkflowDiagnosticCode::duplicate_cycle_component_constraint: return "duplicate_cycle_component_constraint";
        case WorkflowDiagnosticCode::invalid_cycle_constraint: return "invalid_cycle_constraint";
        case WorkflowDiagnosticCode::unbounded_cycle: return "unbounded_cycle";
        case WorkflowDiagnosticCode::unreachable_terminal: return "unreachable_terminal";
        case WorkflowDiagnosticCode::unreachable_work: return "unreachable_work";
        case WorkflowDiagnosticCode::missing_required_dependency: return "missing_required_dependency";
        case WorkflowDiagnosticCode::foreign_run: return "foreign_run";
        case WorkflowDiagnosticCode::foreign_plan: return "foreign_plan";
        case WorkflowDiagnosticCode::foreign_definition: return "foreign_definition";
        case WorkflowDiagnosticCode::foreign_frontier: return "foreign_frontier";
        case WorkflowDiagnosticCode::invalid_revision_sequence: return "invalid_revision_sequence";
        case WorkflowDiagnosticCode::unknown_graph_issue: return "unknown_graph_issue";
    }
    return "unknown";
}

WorkflowDefinition::WorkflowDefinition(
    WorkflowDefinitionRef ref,
    std::vector<SchemaDescriptor> schemas,
    std::vector<WorkflowNodeDescriptor> nodes,
    std::vector<WorkflowPortDescriptor> ports,
    std::vector<WorkflowLinkRecord> links,
    std::vector<WorkflowNodeId> entry_nodes,
    std::vector<WorkflowNodeId> terminal_nodes,
    std::vector<WorkflowNodeId> required_nodes,
    std::vector<InputCardinalityConstraint> input_cardinality,
    std::vector<WorkflowCycleConstraint> cycle_constraints,
    std::string canonical_bytes)
    : m_ref(std::move(ref)),
      m_schemas(std::move(schemas)),
      m_nodes(std::move(nodes)),
      m_ports(std::move(ports)),
      m_links(std::move(links)),
      m_entry_nodes(std::move(entry_nodes)),
      m_terminal_nodes(std::move(terminal_nodes)),
      m_required_nodes(std::move(required_nodes)),
      m_input_cardinality(std::move(input_cardinality)),
      m_cycle_constraints(std::move(cycle_constraints)),
      m_canonical_bytes(std::move(canonical_bytes)) {}

ExecutionPlanRevision::ExecutionPlanRevision(
    ExecutionPlanRef ref,
    WorkflowDefinitionRef definition_ref,
    std::optional<ExecutionPlanRef> predecessor_plan_ref,
    ExecutionFrontierRef basis_frontier_ref,
    std::vector<LogicalWork> work,
    std::vector<LogicalDependency> dependencies,
    std::vector<LogicalWorkId> entry_work,
    std::vector<LogicalWorkId> terminal_work,
    std::vector<PlanCycleConstraint> cycle_constraints,
    std::string canonical_bytes)
    : m_ref(std::move(ref)),
      m_definition_ref(std::move(definition_ref)),
      m_predecessor_plan_ref(std::move(predecessor_plan_ref)),
      m_basis_frontier_ref(std::move(basis_frontier_ref)),
      m_work(std::move(work)),
      m_dependencies(std::move(dependencies)),
      m_entry_work(std::move(entry_work)),
      m_terminal_work(std::move(terminal_work)),
      m_cycle_constraints(std::move(cycle_constraints)),
      m_canonical_bytes(std::move(canonical_bytes)) {}

WorkflowDefinitionValidation WorkflowIrValidator::validate_definition(
    WorkflowDefinitionDraft draft) const {
    normalize_definition_graph(draft);
    sort_ids(draft.entry_nodes);
    sort_ids(draft.terminal_nodes);
    sort_ids(draft.required_nodes);
    normalize_cardinality(draft.input_cardinality);
    normalize_definition_cycles(draft.cycle_constraints);

    Diagnostics diagnostics;
    if (draft.ref.id.empty()) {
        diagnostics.push_back({WorkflowDiagnosticCode::empty_id,
                               "workflow_definition",
                               "workflow definition id must not be empty"});
    }
    if (draft.ref.revision == 0) {
        diagnostics.push_back({WorkflowDiagnosticCode::invalid_revision,
                               draft.ref.id.value(),
                               "workflow definition revision must be non-zero"});
    }

    auto graph_projection = core_graph_projection(draft);
    const auto graph_issues = GraphValidator{}.validate(graph_projection);
    for (const auto& issue : graph_issues) {
        diagnostics.push_back(
            {ir_detail::map_graph_issue_code(issue.code), issue.subject,
             issue.message});
    }

    std::vector<WorkflowNodeId> nodes;
    std::unordered_set<WorkflowNodeId> known_nodes;
    for (const auto& node : draft.nodes) {
        if (!node.id.empty() && known_nodes.insert(node.id).second) {
            nodes.push_back(node.id);
        }
    }
    sort_ids(nodes);

    if (draft.entry_nodes.empty()) {
        diagnostics.push_back({WorkflowDiagnosticCode::missing_reference,
                               "entry_nodes",
                               "workflow requires at least one entry node"});
    }
    if (draft.terminal_nodes.empty()) {
        diagnostics.push_back({WorkflowDiagnosticCode::missing_reference,
                               "terminal_nodes",
                               "workflow requires at least one terminal node"});
    }
    validate_id_list(draft.entry_nodes, known_nodes, "entry_node",
                     WorkflowDiagnosticCode::missing_node, diagnostics);
    validate_id_list(draft.terminal_nodes, known_nodes, "terminal_node",
                     WorkflowDiagnosticCode::missing_node, diagnostics);
    validate_id_list(draft.required_nodes, known_nodes, "required_node",
                     WorkflowDiagnosticCode::missing_node, diagnostics);

    std::unordered_map<WorkflowPortId, const WorkflowPortDescriptor*> ports;
    std::unordered_map<WorkflowPortId, std::uint32_t> incoming_counts;
    for (const auto& port : draft.ports) {
        ports.emplace(port.id, &port);
    }
    for (const auto& link : draft.links) {
        if (incoming_counts[link.destination] !=
            std::numeric_limits<std::uint32_t>::max()) {
            ++incoming_counts[link.destination];
        }
    }
    std::optional<WorkflowPortId> previous_cardinality_port;
    for (const auto& constraint : draft.input_cardinality) {
        if (constraint.port.empty()) {
            diagnostics.push_back({WorkflowDiagnosticCode::empty_id,
                                   "input_cardinality",
                                   "cardinality port must not be empty"});
        }
        if (previous_cardinality_port &&
            *previous_cardinality_port == constraint.port) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::duplicate_reference,
                 constraint.port.value(),
                 "duplicate input cardinality constraint"});
        }
        previous_cardinality_port = constraint.port;
        const auto port = ports.find(constraint.port);
        if (port == ports.end()) {
            diagnostics.push_back({WorkflowDiagnosticCode::missing_port,
                                   constraint.port.value(),
                                   "cardinality constraint port is missing"});
            continue;
        }
        if (port->second->direction != PortDirection::input ||
            (constraint.maximum &&
             constraint.minimum > *constraint.maximum)) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::invalid_cardinality,
                 constraint.port.value(),
                 "cardinality requires an input port and minimum <= maximum"});
            continue;
        }
        const auto count = incoming_counts[constraint.port];
        if (count < constraint.minimum ||
            (constraint.maximum && count > *constraint.maximum)) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::cardinality_violation,
                 constraint.port.value(),
                 "incoming link count violates the declared cardinality"});
        }
    }

    const auto adjacency =
        definition_adjacency(draft.nodes, draft.ports, draft.links);
    const auto reverse = reverse_adjacency(nodes, adjacency);
    const auto components = strongly_connected_components(nodes, adjacency);
    validate_cycle_constraints(draft.cycle_constraints, known_nodes, components,
                               adjacency, diagnostics);

    const auto reachable = reachable_from(draft.entry_nodes, adjacency);
    const auto terminal_reachable = reachable_from(draft.terminal_nodes, reverse);
    for (const auto& required : draft.required_nodes) {
        if (known_nodes.find(required) == known_nodes.end()) continue;
        if (reachable.find(required) == reachable.end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::unreachable_required_node,
                 required.value(),
                 "required node is unreachable from every declared entry"});
        }
        if (terminal_reachable.find(required) == terminal_reachable.end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::no_terminal_path, required.value(),
                 "required node has no path to a declared terminal"});
        }
    }
    for (const auto& terminal : draft.terminal_nodes) {
        if (known_nodes.find(terminal) != known_nodes.end() &&
            reachable.find(terminal) == reachable.end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::unreachable_terminal,
                 terminal.value(),
                 "declared terminal is unreachable from every entry"});
        }
    }
    for (const auto& entry : draft.entry_nodes) {
        if (known_nodes.find(entry) != known_nodes.end() &&
            terminal_reachable.find(entry) == terminal_reachable.end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::no_terminal_path, entry.value(),
                 "entry node has no path to a declared terminal"});
        }
    }
    // Optional nodes that are reachable from an entry are part of the active
    // candidate and must still have a terminal path.  Unreachable optional
    // nodes remain legal as explicitly inactive alternatives in this IR.
    for (const auto& node : draft.nodes) {
        if (node.id.empty() || reachable.find(node.id) == reachable.end()) {
            continue;
        }
        if (std::find(draft.required_nodes.begin(), draft.required_nodes.end(),
                      node.id) != draft.required_nodes.end()) {
            continue;
        }
        if (terminal_reachable.find(node.id) == terminal_reachable.end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::no_terminal_path, node.id.value(),
                 "reachable node has no path to a declared terminal"});
        }
    }

    sort_diagnostics(diagnostics);
    if (!diagnostics.empty()) {
        return {std::nullopt, std::move(diagnostics)};
    }

    auto validated =
        GraphValidator{}.validate_definition(std::move(graph_projection));
    if (!validated) {
        Diagnostics fallback{{WorkflowDiagnosticCode::missing_reference,
                              "workflow_definition",
                              "normalized graph validation failed"}};
        return {std::nullopt, std::move(fallback)};
    }
    auto graph = validated.take_value();
    auto canonical = definition_canonical_bytes(
        draft.ref, graph, draft.entry_nodes, draft.terminal_nodes,
        draft.required_nodes, draft.input_cardinality, draft.cycle_constraints);
    return {WorkflowDefinition{
                std::move(draft.ref), std::move(draft.schemas),
                std::move(draft.nodes), std::move(draft.ports),
                std::move(draft.links),
                std::move(draft.entry_nodes), std::move(draft.terminal_nodes),
                std::move(draft.required_nodes),
                std::move(draft.input_cardinality),
                std::move(draft.cycle_constraints), std::move(canonical)},
            {}};
}

ExecutionPlanValidation WorkflowIrValidator::validate_plan(
    ExecutionPlanDraft draft,
    const WorkflowDefinition& definition) const {
    normalize_plan(draft);
    Diagnostics diagnostics;

    if (draft.ref.run_id.empty()) {
        diagnostics.push_back({WorkflowDiagnosticCode::empty_id, "plan_run",
                               "plan run id must not be empty"});
    }
    if (draft.ref.plan_id.empty()) {
        diagnostics.push_back({WorkflowDiagnosticCode::empty_id, "plan",
                               "plan id must not be empty"});
    }
    if (draft.definition_ref != definition.ref()) {
        diagnostics.push_back({WorkflowDiagnosticCode::foreign_definition,
                               draft.definition_ref.id.value(),
                               "plan references a different workflow definition"});
    }
    if (draft.basis_frontier_ref.run_id != draft.ref.run_id ||
        draft.basis_frontier_ref.plan_ref.run_id != draft.ref.run_id) {
        diagnostics.push_back({WorkflowDiagnosticCode::foreign_run,
                               draft.basis_frontier_ref.run_id.value(),
                               "basis frontier belongs to a different run"});
    }
    if (draft.basis_frontier_ref.plan_ref.plan_id != draft.ref.plan_id) {
        diagnostics.push_back({WorkflowDiagnosticCode::foreign_plan,
                               draft.basis_frontier_ref.plan_ref.plan_id.value(),
                               "basis frontier belongs to a different plan chain"});
    }

    if (draft.ref.revision == 0) {
        if (draft.predecessor_plan_ref) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::invalid_revision_sequence,
                 draft.ref.plan_id.value(),
                 "initial plan revision must not have a predecessor"});
        }
        if (draft.basis_frontier_ref.plan_ref != draft.ref ||
            draft.basis_frontier_ref.revision != 0) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::foreign_frontier,
                 draft.basis_frontier_ref.plan_ref.plan_id.value(),
                 "initial plan requires its own revision-zero basis frontier"});
        }
    } else if (!draft.predecessor_plan_ref) {
        diagnostics.push_back(
            {WorkflowDiagnosticCode::invalid_revision_sequence,
             draft.ref.plan_id.value(),
             "successor plan revision requires a predecessor"});
    } else {
        const auto& predecessor = *draft.predecessor_plan_ref;
        if (predecessor.run_id != draft.ref.run_id) {
            diagnostics.push_back({WorkflowDiagnosticCode::foreign_run,
                                   predecessor.run_id.value(),
                                   "predecessor belongs to a different run"});
        }
        if (predecessor.plan_id != draft.ref.plan_id) {
            diagnostics.push_back({WorkflowDiagnosticCode::foreign_plan,
                                   predecessor.plan_id.value(),
                                   "predecessor belongs to a different plan chain"});
        }
        if (predecessor.revision ==
                std::numeric_limits<Revision>::max() ||
            predecessor.revision + 1 != draft.ref.revision) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::invalid_revision_sequence,
                 draft.ref.plan_id.value(),
                 "successor revision must immediately follow its predecessor"});
        }
        if (draft.basis_frontier_ref.plan_ref != predecessor) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::foreign_frontier,
                 draft.basis_frontier_ref.plan_ref.plan_id.value(),
                 "successor basis frontier must observe the predecessor plan"});
        }
    }

    std::unordered_set<WorkflowNodeId> definition_nodes;
    const auto definition_edges = definition_adjacency(
        definition.nodes(), definition.ports(), definition.links());
    for (const auto& node : definition.nodes()) {
        definition_nodes.insert(node.id);
    }
    const std::set<WorkflowNodeId> definition_entries(
        definition.entry_nodes().begin(), definition.entry_nodes().end());
    const std::set<WorkflowNodeId> definition_terminals(
        definition.terminal_nodes().begin(), definition.terminal_nodes().end());

    std::vector<LogicalWorkId> work_ids;
    std::unordered_set<LogicalWorkId> known_work;
    std::unordered_map<LogicalWorkId, const LogicalWork*> work_by_id;
    std::optional<LogicalWorkId> previous_work;
    for (const auto& work : draft.work) {
        if (work.id.empty()) {
            diagnostics.push_back({WorkflowDiagnosticCode::empty_id, "work",
                                   "logical work id must not be empty"});
        } else if (previous_work && *previous_work == work.id) {
            diagnostics.push_back({WorkflowDiagnosticCode::duplicate_work,
                                   work.id.value(), "duplicate logical work id"});
        }
        previous_work = work.id;
        if (!work.id.empty() && known_work.insert(work.id).second) {
            work_ids.push_back(work.id);
            work_by_id.emplace(work.id, &work);
        }
        if (definition_nodes.find(work.definition_node) == definition_nodes.end()) {
            diagnostics.push_back({WorkflowDiagnosticCode::missing_node,
                                   work.id.value(),
                                   "logical work references an unknown definition node"});
        }
    }
    sort_ids(work_ids);

    std::set<WorkflowNodeId> required_definition_nodes(
        definition.required_nodes().begin(), definition.required_nodes().end());
    std::map<WorkflowNodeId, std::vector<LogicalWorkId>> work_by_definition_node;
    for (const auto& work : draft.work) {
        if (!work.id.empty() && work.required &&
            definition_nodes.find(work.definition_node) != definition_nodes.end()) {
            work_by_definition_node[work.definition_node].push_back(work.id);
        }
    }
    for (auto& entry : work_by_definition_node) {
        sort_ids(entry.second);
    }

    for (const auto& required_node : definition.required_nodes()) {
        const bool represented = std::any_of(
            draft.work.begin(), draft.work.end(),
            [&](const LogicalWork& work) {
                return work.required && work.definition_node == required_node;
            });
        if (!represented) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::missing_reference,
                 required_node.value(),
                 "required definition node lacks required logical work"});
        }
    }

    if (draft.entry_work.empty()) {
        diagnostics.push_back({WorkflowDiagnosticCode::missing_reference,
                               "entry_work",
                               "plan requires at least one entry work item"});
    }
    if (draft.terminal_work.empty()) {
        diagnostics.push_back({WorkflowDiagnosticCode::missing_reference,
                               "terminal_work",
                               "plan requires at least one terminal work item"});
    }
    validate_id_list(draft.entry_work, known_work, "entry_work",
                     WorkflowDiagnosticCode::missing_reference, diagnostics);
    validate_id_list(draft.terminal_work, known_work, "terminal_work",
                     WorkflowDiagnosticCode::missing_reference, diagnostics);
    for (const auto& entry : draft.entry_work) {
        const auto work = work_by_id.find(entry);
        if (work != work_by_id.end() &&
            definition_entries.find(work->second->definition_node) ==
                definition_entries.end()) {
            diagnostics.push_back({WorkflowDiagnosticCode::missing_reference,
                                   entry.value(),
                                   "entry work does not reference a definition entry"});
        }
    }
    for (const auto& terminal : draft.terminal_work) {
        const auto work = work_by_id.find(terminal);
        if (work != work_by_id.end() &&
            definition_terminals.find(work->second->definition_node) ==
                definition_terminals.end()) {
            diagnostics.push_back({WorkflowDiagnosticCode::missing_reference,
                                   terminal.value(),
                                   "terminal work does not reference a definition terminal"});
        }
    }

    std::map<LogicalWorkId, std::vector<LogicalWorkId>> adjacency;
    for (const auto& work : work_ids) adjacency[work];
    std::set<std::pair<LogicalWorkId, LogicalWorkId>> dependency_endpoints;
    std::optional<LogicalDependencyId> previous_dependency;
    for (const auto& dependency : draft.dependencies) {
        if (dependency.id.empty()) {
            diagnostics.push_back({WorkflowDiagnosticCode::empty_id,
                                   "dependency",
                                   "logical dependency id must not be empty"});
        } else if (previous_dependency &&
                   *previous_dependency == dependency.id) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::duplicate_dependency,
                 dependency.id.value(), "duplicate logical dependency id"});
        }
        previous_dependency = dependency.id;
        if (!dependency.predecessor.empty() && !dependency.successor.empty() &&
            !dependency_endpoints
                 .emplace(dependency.predecessor, dependency.successor)
                 .second) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::duplicate_dependency_endpoint,
                 dependency.id.value(), "duplicate dependency endpoint pair"});
        }
        const auto predecessor = work_by_id.find(dependency.predecessor);
        const auto successor = work_by_id.find(dependency.successor);
        if (predecessor == work_by_id.end()) {
            diagnostics.push_back({WorkflowDiagnosticCode::missing_reference,
                                   dependency.id.value() + ":predecessor",
                                   "dependency predecessor is missing"});
        }
        if (successor == work_by_id.end()) {
            diagnostics.push_back({WorkflowDiagnosticCode::missing_reference,
                                   dependency.id.value() + ":successor",
                                   "dependency successor is missing"});
        }
        if (predecessor == work_by_id.end() || successor == work_by_id.end()) {
            continue;
        }
        adjacency[dependency.predecessor].push_back(dependency.successor);
        const auto declared = definition_edges.find(
            predecessor->second->definition_node);
        if (declared == definition_edges.end() ||
            std::find(declared->second.begin(), declared->second.end(),
                      successor->second->definition_node) ==
                declared->second.end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::dependency_not_declared,
                 dependency.id.value(),
                 "plan dependency is not declared by the workflow graph"});
        }
    }
    for (auto& entry : adjacency) {
        sort_ids(entry.second);
        entry.second.erase(std::unique(entry.second.begin(), entry.second.end()),
                           entry.second.end());
    }

    // The revision-zero plan is the structural materialization of the
    // workflow definition.  Every edge between represented required nodes
    // must therefore survive in that first plan.  Successor revisions may
    // intentionally remove a pending dependency, but that is an adaptive
    // admission decision and requires lineage/evidence outside this IR.
    if (draft.ref.revision == 0) {
        for (const auto& entry : definition_edges) {
            if (required_definition_nodes.find(entry.first) ==
                required_definition_nodes.end()) {
                continue;
            }
            const auto predecessor_work = work_by_definition_node.find(entry.first);
            if (predecessor_work == work_by_definition_node.end()) {
                continue;
            }
            for (const auto& successor_node : entry.second) {
                if (required_definition_nodes.find(successor_node) ==
                    required_definition_nodes.end()) {
                    continue;
                }
                const auto successor_work =
                    work_by_definition_node.find(successor_node);
                if (successor_work == work_by_definition_node.end()) {
                    continue;
                }
                const bool preserved = std::any_of(
                    predecessor_work->second.begin(),
                    predecessor_work->second.end(), [&](const LogicalWorkId& predecessor) {
                        return std::any_of(
                            successor_work->second.begin(),
                            successor_work->second.end(),
                            [&](const LogicalWorkId& successor) {
                                return dependency_endpoints.find(
                                           {predecessor, successor}) !=
                                       dependency_endpoints.end();
                            });
                    });
                if (!preserved) {
                    diagnostics.push_back(
                        {WorkflowDiagnosticCode::missing_required_dependency,
                         entry.first.value() + "->" + successor_node.value(),
                         "initial plan omits a required workflow dependency"});
                }
            }
        }
    }

    const auto reverse = reverse_adjacency(work_ids, adjacency);
    const auto components = strongly_connected_components(work_ids, adjacency);
    validate_cycle_constraints(draft.cycle_constraints, known_work, components,
                               adjacency, diagnostics);

    for (const auto& constraint : draft.cycle_constraints) {
        std::vector<WorkflowNodeId> definition_members;
        bool all_resolved = true;
        for (const auto& member : constraint.members) {
            const auto work = work_by_id.find(member);
            if (work == work_by_id.end()) {
                all_resolved = false;
                break;
            }
            definition_members.push_back(work->second->definition_node);
        }
        if (!all_resolved) continue;
        sort_ids(definition_members);
        definition_members.erase(
            std::unique(definition_members.begin(), definition_members.end()),
            definition_members.end());
        const auto declared = std::find_if(
            definition.cycle_constraints().begin(),
            definition.cycle_constraints().end(),
            [&](const WorkflowCycleConstraint& candidate) {
                return candidate.members == definition_members &&
                       constraint.maximum_iterations <=
                           candidate.maximum_iterations;
            });
        if (declared == definition.cycle_constraints().end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::invalid_cycle_constraint,
                 constraint.id.value(),
                 "plan cycle is not covered by the workflow-definition bound"});
        }
    }

    const auto reachable = reachable_from(draft.entry_work, adjacency);
    const auto terminal_reachable = reachable_from(draft.terminal_work, reverse);
    for (const auto& work : draft.work) {
        if (!work.required || work.id.empty()) continue;
        if (reachable.find(work.id) == reachable.end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::unreachable_required_node,
                 work.id.value(),
                 "required work is unreachable from every plan entry"});
        }
        if (terminal_reachable.find(work.id) == terminal_reachable.end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::no_terminal_path, work.id.value(),
                 "required work has no path to plan terminal work"});
        }
    }
    for (const auto& work : draft.work) {
        if (work.required || work.id.empty()) continue;
        if (reachable.find(work.id) == reachable.end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::unreachable_work, work.id.value(),
                 "optional work is unreachable from every plan entry"});
        } else if (terminal_reachable.find(work.id) ==
                   terminal_reachable.end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::no_terminal_path, work.id.value(),
                 "optional work has no path to plan terminal work"});
        }
    }
    for (const auto& terminal : draft.terminal_work) {
        if (known_work.find(terminal) != known_work.end() &&
            reachable.find(terminal) == reachable.end()) {
            diagnostics.push_back(
                {WorkflowDiagnosticCode::unreachable_terminal, terminal.value(),
                 "declared terminal work is unreachable from every plan entry"});
        }
    }

    sort_diagnostics(diagnostics);
    if (!diagnostics.empty()) {
        return {std::nullopt, std::move(diagnostics)};
    }

    auto canonical = plan_canonical_bytes(draft);
    return {ExecutionPlanRevision{
                std::move(draft.ref), std::move(draft.definition_ref),
                std::move(draft.predecessor_plan_ref),
                std::move(draft.basis_frontier_ref), std::move(draft.work),
                std::move(draft.dependencies), std::move(draft.entry_work),
                std::move(draft.terminal_work),
                std::move(draft.cycle_constraints), std::move(canonical)},
            {}};
}

std::string canonical_execution_plan_bytes(const ExecutionPlanDraft& draft) {
    return plan_canonical_bytes(draft);
}

std::vector<WorkflowDiagnostic> WorkflowIrValidator::validate_preconditions(
    const ExecutionPlanPreconditions& preconditions) const {
    Diagnostics diagnostics;
    const auto& plan = preconditions.expected_plan_ref;
    const auto& frontier = preconditions.expected_frontier_ref;
    if (plan.run_id.empty()) {
        diagnostics.push_back({WorkflowDiagnosticCode::empty_id,
                               "expected_plan_run",
                               "expected plan run id must not be empty"});
    }
    if (plan.plan_id.empty()) {
        diagnostics.push_back({WorkflowDiagnosticCode::empty_id,
                               "expected_plan",
                               "expected plan id must not be empty"});
    }
    if (frontier.run_id != plan.run_id ||
        frontier.plan_ref.run_id != plan.run_id) {
        diagnostics.push_back({WorkflowDiagnosticCode::foreign_run,
                               frontier.run_id.value(),
                               "expected frontier belongs to a different run"});
    }
    if (frontier.plan_ref.plan_id != plan.plan_id) {
        diagnostics.push_back({WorkflowDiagnosticCode::foreign_plan,
                               frontier.plan_ref.plan_id.value(),
                               "expected frontier belongs to a different plan"});
    }
    if (frontier.plan_ref != plan) {
        diagnostics.push_back({WorkflowDiagnosticCode::foreign_frontier,
                               frontier.plan_ref.plan_id.value(),
                               "expected frontier does not observe the expected plan revision"});
    }
    sort_diagnostics(diagnostics);
    return diagnostics;
}

}  // namespace adelia::workflow
