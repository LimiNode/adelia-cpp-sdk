# 5. Workflow и координатор: зачем нужен второй уровень

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Предыдущая глава](04-time-and-sensors.md) · [К оглавлению](README.md) · [English](../en/05-workflows.md) · [Следующая глава](06-host-and-providers.md)


## 5.1. Задача: загрузить, проверить и собрать результат

Приложению нужно получить документ, независимо проверить параметры запроса и
собрать итог после обеих работ. Граф отвечает за доставку сообщений между
компонентами. Дополнительно нужно знать, какие работы данного запуска готовы,
какая попытка начата и можно ли принять её результат. Это ответственность
локального координатора.

```mermaid
flowchart TB
  L[load] --> A[aggregate]
  C[check] --> A
```

| Уровень | Что задаёт |
| --- | --- |
| Граф runtime | Компоненты, порты и маршруты сообщений |
| `WorkflowDefinition` | Допустимые типы работ, связи и требования процедуры |
| `ExecutionPlanRevision` | Конкретные работы одного запуска и зависимости |
| Состояние координатора | Готовность, текущие попытки и принятые завершения |

Определение может использоваться во многих запусках. План и `LogicalWorkId`
привязаны к запуску; `CoordinatorWorkAttemptRef` обозначает точную попытку.
`ExecutionFrontierRef` меняется после принятых операций даже без новой ревизии
плана. Это разные идентичности, не ID внешнего физического эффекта.

## 5.2. Определение и проверенный план

Следующие две функции — точные фрагменты [workflow_support.hpp](../../../examples/developer_guide/workflow_support.hpp).
Они находятся в `namespace guide`, после включения `graph_support.hpp` и
`<adelia/workflow.hpp>`. `require` проверяет учебные условия; validator возвращает
отдельное значение только при успешной проверке.

```cpp
inline adelia::workflow::WorkflowDefinition workflow_definition() {
    using namespace adelia;
    using namespace adelia::workflow;
    WorkflowDefinitionDraft draft;
    draft.ref = {WorkflowDefinitionId{"guide-analysis"}, 1};
    draft.schemas = {{SchemaId{"guide.text"}, 1}};
    draft.nodes = {{WorkflowNodeId{"load"}, "load", SchemaId{"guide.text"}, 1},
                    {WorkflowNodeId{"check"}, "check", SchemaId{"guide.text"}, 1},
                    {WorkflowNodeId{"aggregate"}, "aggregate", SchemaId{"guide.text"}, 1}};
    draft.ports = {
        {WorkflowPortId{"load.out"}, WorkflowNodeId{"load"}, PortDirection::output, SchemaId{"guide.text"}, 1, false},
        {WorkflowPortId{"check.out"}, WorkflowNodeId{"check"}, PortDirection::output, SchemaId{"guide.text"}, 1, false},
        {WorkflowPortId{"aggregate.in"}, WorkflowNodeId{"aggregate"}, PortDirection::input, SchemaId{"guide.text"}, 1, true}};
    draft.links = {{WorkflowLinkId{"load-aggregate"}, WorkflowPortId{"load.out"}, WorkflowPortId{"aggregate.in"}},
                    {WorkflowLinkId{"check-aggregate"}, WorkflowPortId{"check.out"}, WorkflowPortId{"aggregate.in"}}};
    draft.entry_nodes = {WorkflowNodeId{"load"}, WorkflowNodeId{"check"}};
    draft.terminal_nodes = {WorkflowNodeId{"aggregate"}};
    draft.required_nodes = {WorkflowNodeId{"load"}, WorkflowNodeId{"check"}, WorkflowNodeId{"aggregate"}};
    draft.input_cardinality = {{WorkflowPortId{"aggregate.in"}, 2, 2}};
    auto validated = WorkflowIrValidator{}.validate_definition(std::move(draft));
    require(static_cast<bool>(validated), "invalid example workflow definition");
    return *validated.value;
}
```

```cpp
inline adelia::workflow::ExecutionPlanRevision workflow_plan(
    const adelia::workflow::WorkflowDefinition& definition, const std::string& run) {
    using namespace adelia::workflow;
    ExecutionPlanDraft draft;
    draft.ref = {WorkflowRunId{run}, ExecutionPlanId{"guide-plan"}, 0};
    draft.definition_ref = definition.ref();
    draft.basis_frontier_ref = {draft.ref.run_id, draft.ref, 0};
    draft.work = {{LogicalWorkId{"load-" + run}, WorkflowNodeId{"load"}, true},
                  {LogicalWorkId{"check-" + run}, WorkflowNodeId{"check"}, true},
                  {LogicalWorkId{"aggregate-" + run}, WorkflowNodeId{"aggregate"}, true}};
    draft.dependencies = {{LogicalDependencyId{"load-aggregate"}, LogicalWorkId{"load-" + run}, LogicalWorkId{"aggregate-" + run}},
                           {LogicalDependencyId{"check-aggregate"}, LogicalWorkId{"check-" + run}, LogicalWorkId{"aggregate-" + run}}};
    draft.entry_work = {LogicalWorkId{"load-" + run}, LogicalWorkId{"check-" + run}};
    draft.terminal_work = {LogicalWorkId{"aggregate-" + run}};
    auto validated = WorkflowIrValidator{}.validate_plan(std::move(draft), definition);
    require(static_cast<bool>(validated), "invalid example workflow plan");
    return *validated.value;
}
```

Полная программа двух запусков, с теми же учебными заголовками рядом:

```cpp
#include "workflow_support.hpp"

#include <iostream>

int main() try {
    using namespace adelia::workflow;
    const auto definition = guide::workflow_definition();
    const auto first = guide::workflow_plan(definition, "document-A");
    const auto second = guide::workflow_plan(definition, "document-B");
    guide::require(first.definition_ref() == second.definition_ref(), "definitions differ");
    guide::require(first.ref().run_id != second.ref().run_id, "runs alias");
    guide::require(first.ref() != second.ref(), "plan references alias");
    guide::require(first.work().front().id != second.work().front().id, "work identities alias");
    ExecutionPlanDraft invalid;
    invalid.ref = {WorkflowRunId{"invalid"}, ExecutionPlanId{"plan"}, 0};
    invalid.definition_ref = definition.ref();
    invalid.basis_frontier_ref = {invalid.ref.run_id, invalid.ref, 0};
    invalid.work = {{LogicalWorkId{"unknown"}, WorkflowNodeId{"not-in-definition"}, true}};
    guide::require(!WorkflowIrValidator{}.validate_plan(invalid, definition), "invalid plan accepted");
    std::cout << "one definition; two runs; distinct plan/work identities; invalid plan rejected\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

`input_cardinality` требует две входящие связи для одного объявленного входного
порта `aggregate.in`. Зависимости плана ссылаются на конкретные работы.
`workflow_definition_plan.cpp` создаёт планы для
`document-A` и `document-B`, проверяет общий `definition_ref`, разные run/plan/work
идентификаторы и отклонение неизвестного узла. Его полный вывод:

```text
one definition; two runs; distinct plan/work identities; invalid plan rejected
```

## 5.3. От готовой работы к точной попытке

Полная программа [workflow_coordinator.cpp](../../../examples/developer_guide/workflow_coordinator.cpp)
использует тот же `workflow_support.hpp` рядом с `graph_support.hpp`:

```cpp
#include "workflow_support.hpp"

#include <iostream>

int main() try {
    using namespace adelia::workflow;
    const auto definition = guide::workflow_definition();
    guide::RamPublication publication;
    LocalWorkflowCoordinator coordinator(guide::workflow_plan(definition, "A"), publication);
    const LogicalWorkId load{"load-A"}, check{"check-A"}, aggregate{"aggregate-A"};
    const auto observed = coordinator.observe_preconditions();
    const auto blocked = coordinator.begin_work(observed, aggregate, CoordinatorWorkAttemptId{"too-early"});
    guide::require(blocked.disposition == CoordinatorOperationDisposition::Rejected && publication.records.empty(),
                   "blocked work changed history");
    const auto ready = coordinator.eligible_work(2);
    guide::require(ready.work_ids.size() == 2U && !ready.has_more, "independent work is not ready");
    const auto load_attempt = guide::begin(coordinator, load, "load-1");
    const auto check_attempt = guide::begin(coordinator, check, "check-1");
    const auto records_before = publication.records.size();
    const auto stale = coordinator.resolve_work(observed, load_attempt, LocalWorkResolution::CommittedCompleted);
    guide::require(stale.disposition == CoordinatorOperationDisposition::Stale &&
        publication.records.size() == records_before, "stale CAS mutated state");
    guide::committed(coordinator.resolve_work(coordinator.observe_preconditions(), load_attempt,
                                              LocalWorkResolution::CommittedCompleted));
    guide::require(coordinator.find_work_state(aggregate) != nullptr &&
        coordinator.find_work_state(aggregate)->disposition == LocalWorkDisposition::PendingBlocked,
        "aggregation was released before all prerequisites");
    guide::committed(coordinator.resolve_work(coordinator.observe_preconditions(), check_attempt,
                                              LocalWorkResolution::CommittedCompleted));
    const auto duplicate_before = publication.records.size();
    const auto duplicate = coordinator.resolve_work(coordinator.observe_preconditions(), check_attempt,
                                                      LocalWorkResolution::CommittedCompleted);
    guide::require(duplicate.disposition == CoordinatorOperationDisposition::Rejected &&
        publication.records.size() == duplicate_before, "duplicate completion mutated history");
    const auto aggregate_attempt = guide::begin(coordinator, aggregate, "aggregate-1");
    guide::committed(coordinator.resolve_work(coordinator.observe_preconditions(), aggregate_attempt,
                                              LocalWorkResolution::CommittedCompleted));
    guide::require(coordinator.eligible_work(1).work_ids.empty(), "unexpected ready work");
    guide::require(!coordinator.current_attempt(LogicalWorkId{"absent"}), "absent attempt exists");
    std::cout << "two independent works -> aggregate; blocked/stale/duplicate rejected\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

Учебный `guide::begin` раскрывает важный порядок: сначала принятый Begin, затем
самостоятельная копия идентификатора попытки:

```cpp
inline adelia::workflow::CoordinatorWorkAttemptRef begin(
    adelia::workflow::LocalWorkflowCoordinator& coordinator,
    const adelia::workflow::LogicalWorkId& work, const char* attempt_id) {
    committed(coordinator.begin_work(coordinator.observe_preconditions(), work,
        adelia::workflow::CoordinatorWorkAttemptId{attempt_id}));
    const auto attempt = coordinator.current_attempt(work);
    require(attempt.has_value(), "committed begin has no current attempt");
    return *attempt;
}
```

`guide::committed` требует disposition `Committed`. `RamPublication::publish`
добавляет запись в вектор и возвращает `Committed`; это публикация в RAM,
не долговременное сохранение. Между `begin_work` и `resolve_work` приложение
выполняет работу. В этой программе это проверка жизненного цикла без настоящего
скачивания документа. Координатор сам не запускает функции, потоки или HTTP.

| Операция | Наблюдаемый результат |
| --- | --- |
| Начать `aggregate` до предпосылок | `Rejected`, история не меняется |
| `eligible_work(2)` вначале | `load-A`, `check-A`; порядок определён координатором |
| Завершить с observation до Begin | `Stale`, нет новой записи |
| Завершить load | aggregate ещё `PendingBlocked` |
| Завершить check | aggregate можно начать |
| Повторить завершение check | `Rejected`, нет новой записи |

Ожидаемый вывод: `two independent works -> aggregate; blocked/stale/duplicate rejected`.

`observe_preconditions` возвращает копию plan/frontier. `current_attempt` —
самостоятельный optional. `find_work_state` — заимствованный nullable-указатель;
прекрати использовать его до любой попытки мутации, даже отклонённой. После
`Stale` нельзя просто освежить CAS и протолкнуть старый ответ: сначала проверь
run/plan/attempt и применимость результата.

Неуспешные терминальные состояния не удовлетворяют зависимости успеха.
Wakeup API описывает обязательство и наблюдение, не живой таймер. Неизвестный
исход публикации блокирует дальнейшую мутацию до допустимого восстановления.
Профиль Join J0 с фиксированным составом участников реализован и показан ниже.
Динамические планы, общие динамические joins и универсальное возобновление
workflow через Resume пока не реализованы.

## 5.4. Завершение ожидания и успех результата

Ниже — полная проверочная программа с теми же двумя обязательными участниками.
Она задаёт **альтернативные фиксированные снимки** для чистого `JoinEvaluator`.
Это не поток живых обновлений: в приложении batch должен строить доверенный
адаптер по одному согласованному frontier, а не произвольный провайдер.

```cpp
#include "workflow_support.hpp"

int main() {
    using namespace adelia::workflow;
    const auto definition = guide::workflow_definition();
    const auto plan = guide::workflow_plan(definition, "join-example");
    const ExecutionFrontierRef frontier{plan.ref().run_id, plan.ref(), 1};
    const LogicalWorkId load{"load-join-example"}, check{"check-join-example"};
    JoinEvaluator join({JoinScopeId{"load-check"}, plan.ref(), frontier, 1},
                       {{load, true}, {check, true}});
    const auto waiting = join.evaluate({frontier, 1, {{load, JoinMemberDisposition::Completed}}});
    guide::require(waiting && waiting.value->release == JoinReleaseDisposition::Waiting, "missing member released");
    const auto complete = join.evaluate({frontier, 1,
        {{load, JoinMemberDisposition::Completed}, {check, JoinMemberDisposition::Completed}}});
    guide::require(complete && complete.value->release == JoinReleaseDisposition::Released &&
        complete.value->outcome == JoinOutcomeDisposition::Complete, "successful join failed");
    for (const auto failed : {JoinMemberDisposition::Failed, JoinMemberDisposition::Cancelled, JoinMemberDisposition::Unknown}) {
        const auto result = join.evaluate({frontier, 1, {{load, JoinMemberDisposition::Completed}, {check, failed}}});
        guide::require(result && result.value->release == JoinReleaseDisposition::Released &&
            result.value->outcome == JoinOutcomeDisposition::Indeterminate, "release mistaken for success");
    }
    guide::require(!join.evaluate({frontier, 2, {}}), "wrong epoch accepted");
}
```

| Обязательные наблюдения | Release | Outcome |
| --- | --- | --- |
| load Completed, check отсутствует | Waiting | Indeterminate |
| оба Completed | Released | Complete |
| Completed и Failed/Cancelled/Unknown | Released | Indeterminate |

Программа завершается с кодом 0 без вывода. Неверные epoch/frontier или состав
batch отклоняются как ошибочный вход. J0 не запускает агрегатор и не разрешает
внешние действия; факт `Released` не означает достижение цели.
