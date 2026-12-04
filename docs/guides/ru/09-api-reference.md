# 9. Справочник API

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Предыдущая глава](08-agents-and-authority.md) · [К оглавлению](README.md) · [English](../en/09-api-reference.md)


## 9.1. Как выбирать интерфейс

Исходный coding-agent SDK содержит 54 заголовка; устанавливаются 47. Семь
`detail`/test-support заголовков нужны внутренней сборке и тестам, не являются
публичным include API. Экспортируются 11 CMake-целей. `<adelia.hpp>` и доменные
umbrella headers дают навигацию; ниже перечислены конкретные семейства.

У таблиц общий порядок: задача и ограничения → типы и операции → пример.
Возвращённые наблюдения могут быть владеющими или заимствованными: сверяй
declaration-side комментарии. Сериализуй доступ к mutable owners, не храни
указатели между мутациями. Doxygen дополняет эту главу сигнатурами; известные
пробелы декларационных комментариев не считаются исправленными этим справочником.
Сопоставление декларации с разделом документа служит инвентаризации, а не
доказательством полного описания её семантики.

## 9.2. Core

CMake-цель: `adelia::core`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/core/ids.hpp>`<br>`StrongId` | Различимые домены идентичности; теги не несут данных. StrongId владеет строкой, сравнение не проверяет полномочия.<br>`value, empty, сравнение, hash` | [hello_world](../../../examples/developer_guide/hello_world.cpp) |
| `<adelia/core/result.hpp>`<br>`Failure`, `Result`, `Result< void >` | Успех и ошибка операции; читать только активную альтернативу. take_value заимствует rvalue, исключения возможны.<br>`success, failure, value, take_value, error, FailureCode` | [run_report](../../../examples/developer_guide/run_report.cpp) |
| `<adelia/core/payload.hpp>`<br>`TypedPayload` | Владеющие байты со схемой и ревизией; смысл и формат проверяет кодек.<br>`from_string, as_string` | [temperature_sensor](../../../examples/developer_guide/temperature_sensor.cpp) |
| `<adelia/core/budget.hpp>`<br>`ExecutionBudget` | Ограничения состояния, сообщений и логического deadline; это не таймер прерывания callback.<br>`ExecutionBudget поля` | [run_report](../../../examples/developer_guide/run_report.cpp) |
| `<adelia/core/time.hpp>`<br>`IClock`, `ManualClock`, `SystemClock` | Приложение сериализует доступ; один изменяемый ManualClock на продолжающий runtime. Runtime не продвигает SystemClock.<br>`IClock::now, ManualClock, SystemClock` | [logical_time](../../../examples/developer_guide/logical_time.cpp) |
| `<adelia/core/graph.hpp>`<br>`GraphIssue`, `GraphValidator`, `LinkRecord`, `NodeDescriptor`, `PortDescriptor`, `SchemaDescriptor`, `SystemDefinition`, `ValidatedSystemDefinition` | Объявления топологии и проверенный fingerprint; валидация не создаёт исполнителей.<br>`GraphValidator::validate, GraphValidator::validate_definition, описания, порты, связи` | [hello_graph](../../../examples/developer_guide/hello_graph.cpp) |
| `<adelia/core/signal.hpp>`<br>`SignalDraft`, `SignalEnvelope` | Ingress draft не назначает событие; envelope содержит назначенную runtime идентичность и причинность.<br>`SignalDraft::for_ingress, SignalEnvelope поля` | [hello_graph](../../../examples/developer_guide/hello_graph.cpp) |
| `<adelia/core/runtime_event.hpp>`<br>`RuntimeEventIdentity`, `RuntimeEventRef` | Идентичность события привязана к runtime/replica; ссылка не доказывает актуальность или истинность.<br>`RuntimeEventIdentity, RuntimeEventRef проверка` | [snapshot_replay](../../../examples/developer_guide/snapshot_replay.cpp) |
| `<adelia/core/digest.hpp>`<br>`CanonicalDigestProfile`, `QualifiedDigest` | Профиль квалифицирует digest; совпадение байтов не аутентифицирует источник.<br>`digest_canonical_bytes, QualifiedDigest, CanonicalDigestProfile` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |

`digest_canonical_bytes(profile, bytes)` вычисляет дайджест байтов, которые
вызывающий код уже привёл к канонической форме, и возвращает `Result<QualifiedDigest>`.
Сейчас поддерживается алгоритм sha-256/v1; профиль указывает правила
нормализации. Функция не выбирает эти правила и не подтверждает подлинность
источника.

## 9.3. GraphBuilder

CMake-цель: `adelia::core`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/GraphBuilder.hpp>`<br>`GraphBuilder`, `GraphBuilder::NodeHandle`, `GraphBuilder::PortHandle`, `GraphNodeSpec` | Handles принадлежат builder; moved-from/чужие handles отклоняются. build проверяет граф.<br>`add_schema, add_node, add_input, add_output, add_external_input, add_required_input, connect, owns, build` | [hello_graph](../../../examples/developer_guide/hello_graph.cpp); [contract](../../guides/typed-graph-api.md) |

## 9.4. Runtime

CMake-цель: `adelia::runtime`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/runtime/node.hpp>`<br>`INodeBehavior`, `NodeRegistration`, `NodeTransitionInput`, `NodeTransitionOutput`, `OutputPortBinding`, `PermittedPerspective`, `PortEmission` | Callback получает копию локальных данных и предлагает состояние/сообщения. Владение behavior передаётся при регистрации.<br>`transition, emit, OutputPortBinding, NodeRegistration, PermittedPerspective` | [temperature_sensor](../../../examples/developer_guide/temperature_sensor.cpp); [contract](../../guides/typed-graph-api.md) |
| `<adelia/runtime/DeterministicRuntime.hpp>`<br>`DeterministicRuntime`, `FailureObservation`, `JournalPage`, `NodeInspection`, `ReplayResult`, `RunReport`, `RuntimeInspectionSnapshot`, `StepResult` | Сериализованный владелец состояния; seal до ingress, отчёт различает отказы и операционную неопределённость.<br>`register_node, seal, submit, step, run, pause, resume, advance_time, advance_time_to, inspect, inspect_node, read_journal, set_perspective, snapshot, restore, replay, historical_perspective, reconstruct_system` | [run_report](../../../examples/developer_guide/run_report.cpp); [contract](../../guides/typed-graph-api.md) |
| `<adelia/runtime/journal.hpp>`<br>`InMemoryJournal`, `JournalRecord` | Упорядоченная история наблюдений; semantic_journal не сериализует все payload.<br>`JournalRecord, JournalEventKind, InMemoryJournal, semantic_journal` | [snapshot_replay](../../../examples/developer_guide/snapshot_replay.cpp) |
| `<adelia/runtime/snapshot.hpp>`<br>`NodeStateSnapshot`, `RuntimeSnapshot` | Snapshot владеет состоянием и очередью; нужен совместимый pristine restore target и ManualClock.<br>`RuntimeSnapshot, NodeStateSnapshot, ReplayMode` | [snapshot_replay](../../../examples/developer_guide/snapshot_replay.cpp) |
| `<adelia/runtime/checkpoint_codec.hpp>`<br>`RuntimeCheckpointLimits` | Версионированное кодирование снимка с лимитами; decode не выполняет callback и не доказывает семантическую корректность состояния.<br>`encode_runtime_checkpoint, decode_runtime_checkpoint, RuntimeCheckpointLimits` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |
| `<adelia/runtime/reconstruction.hpp>`<br>`HistoricalPerspectiveView`, `PerspectiveFreshness`, `ReconstructionFrontier`, `ReconstructionUnreachableNode`, `SystemReconstruction` | Операторские исторические проекции на включительной границе, с явной неполнотой и актуальностью.<br>`HistoricalPerspectiveView, ReconstructionFrontier, SystemReconstruction` | [snapshot_replay](../../../examples/developer_guide/snapshot_replay.cpp) |
| `<adelia/runtime/action_intent.hpp>`<br>`ActionIntent`, `ActionIntentDraft` | Структурированные предложения эффектов; непустые drafts текущий runtime отклоняет.<br>`ActionIntent, ActionIntentDraft` | [coding_agent](../../../examples/developer_guide/coding_agent.cpp) |

## 9.5. Typed и standard nodes

CMake-цель: `adelia::standard_nodes`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/standard_nodes.hpp>`<br>`LocalFunctionAdapter`, `LocalFunctionAdapterConfig`, `ResourceBounds`, `SchemaRef` | Синхронный адаптер доверенной функции с лимитами; не изолирует C++-код. Локальный ключ не адрес получателя.<br>`schema_compatibility_check, typed_transform, predicate_gate, artifact_compare, make_local_function_adapter` | [starter_components](../../../examples/developer_guide/starter_components.cpp); [contract](../../guides/typed-graph-api.md) |
| `<adelia/typed_nodes.hpp>`<br>`PayloadCodec`, `PayloadCodec< std::int64_t >`, `PayloadCodec< std::string >` | Codec связывается с точными schema/version. Callable копируемый; начальное состояние и budgets явные.<br>`PayloadCodec, encode_payload, decode_payload, make_typed_transform, register_typed_transform` | [hello_world](../../../examples/developer_guide/hello_world.cpp); [contract](../../guides/typed-graph-api.md) |

## 9.6. Starter nodes

CMake-цель: `adelia::standard_nodes`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/starter_nodes.hpp>`<br>`ApprovalDecision`, `EffectBatchResult`, `EffectRequest`, `HoldGate`, `HoldRequest`, `HoldResult`, `OrderedReducer`, `PredicateRouter`, `ReducerInput`, `ReducerResult`, `RetrievalItem`, `RetrievalRequest`, `RetrievalResponse`, `RetryDecision`, `RetryPolicy`, `RouterDecision`, `RouterRule`, `RuleRouter` | Чистые ограниченные политики не выполняют инструменты, поиск или эффекты; порядок reducer задаёт приложение.<br>`RuleRouter, PredicateRouter, OrderedReducer, HoldGate, RetryPolicy, validate_retrieval, validate_effect_batch` | [starter_components](../../../examples/developer_guide/starter_components.cpp); [contract](../../STARTER_COMPONENTS.md) |

`RuleRouter::evaluate` / `PredicateRouter::evaluate` выбирают маршрут; не меняют
граф. `OrderedReducer::reduce` различает неполноту, дубликат, неизвестного участника
и неверный порядок. `HoldGate` проверяет решение человека и точную привязку;
`RetryPolicy` не повторяет неизвестный внешний эффект автоматически.
`validate_retrieval` проверяет привязку и свежесть ответа, но не делает поиск;
`validate_effect_batch` проверяет ограниченный пакет, но не исполняет его.

## 9.7. Graph config

CMake-цель: `adelia::graph_config`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/graph_config.hpp>`<br>`ConfigurationDiagnostic`, `DecodeLimits`, `DefinitionIdentity`, `ExternalBinding`, `FormatVersion`, `GraphConfigurationDocument`, `NodeConfiguration`, `NodeImplementationDescriptor`, `NodeImplementationRegistry`, `ResolvedNodeImplementation` | JSON-конфигурация и разрешённые implementation tokens; C++-фабрики предоставляет приложение.<br>`decode, validate, encode, topology_fingerprint, host_configuration_fingerprint, NodeImplementationRegistry::register_implementation, NodeImplementationRegistry::resolve` | [main](../../../examples/developer_guide/../embedded_graph_consumer/main.cpp) |

Обе функции fingerprint проверяют конфигурацию. `topology_fingerprint`
возвращает `Result<std::string>`: значение успешного результата содержит
канонические байты структуры проверенного графа. `host_configuration_fingerprint`
возвращает `Result<QualifiedDigest>`: дайджест охватывает эту топологию,
идентичность определения, ссылки на конфигурацию
узлов и внешние привязки. Равенство топологии не означает равенства
конфигурации приложения.

## 9.8. Embedded host

CMake-цель: `adelia::embedded_host`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/embedded_host.hpp>`<br>`DeliveryReport`, `EmbeddedGraphHost`, `HostFactory`, `IStreamComponent`, `StreamBindingDeclaration`, `SyntheticSample` | Host владеет жизненным циклом и ресурсами; вызовы сериализованы, повторный вход запрещён. Проверяет поколение привязки и границы очереди.<br>`prepare, start, deliver, deliver_report, drain, run_pending, advance_time_to, stop, shutdown, HostFactory, IStreamComponent` | [main](../../../examples/developer_guide/../embedded_graph_host/main.cpp) |

## 9.9. Workflow и Join

CMake-цель: `adelia::workflow`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/workflow/ir.hpp>`<br>`ExecutionFrontierRef`, `ExecutionPlanDraft`, `ExecutionPlanPreconditions`, `ExecutionPlanRef`, `ExecutionPlanRevision`, `ExecutionPlanValidation`, `InputCardinalityConstraint`, `LogicalDependency`, `LogicalWork`, `PlanCycleConstraint`, `WorkflowCycleConstraint`, `WorkflowDefinition`, `WorkflowDefinitionDraft`, `WorkflowDefinitionRef`, `WorkflowDefinitionValidation`, `WorkflowDiagnostic`, `WorkflowIrValidator`, `WorkflowLinkRecord`, `WorkflowNodeDescriptor`, `WorkflowPortDescriptor` | Проверенные неизменяемые ревизии определения и плана; логическая работа и попытка имеют разные идентичности.<br>`WorkflowDefinitionDraft, ExecutionPlanDraft, WorkflowIrValidator::validate_definition, WorkflowIrValidator::validate_plan, WorkflowIrValidator::validate_preconditions, *Ref, preconditions, diagnostics` | [workflow_definition_plan](../../../examples/developer_guide/workflow_definition_plan.cpp) |
| `<adelia/workflow/coordinator.hpp>`<br>`CoordinatorBounds`, `CoordinatorEligibleWork`, `CoordinatorOperationResult`, `CoordinatorPlanAdmission`, `CoordinatorPublicationBoundary`, `CoordinatorPublicationResult`, `CoordinatorReplayProjection`, `CoordinatorReplayResult`, `CoordinatorTransitionRecord`, `CoordinatorWakeupObligation`, `CoordinatorWorkAttemptRef`, `CoordinatorWorkState`, `FixedPlanCoordinatorCheckpoint`, `LocalWorkflowCoordinator` | Проверяет зависимости и публикацию; запись в RAM не долговременна. Заимствованное состояние нельзя хранить до попытки мутации.<br>`current_plan, current_frontier_ref, eligible_work, begin_work, current_attempt, find_work_state, observe_preconditions, resolve_work, register_wakeup, deliver_wakeup, replay, checkpoint_fixed_plan, recover_fixed_plan` | [workflow_coordinator](../../../examples/developer_guide/workflow_coordinator.cpp) |
| `<adelia/workflow/checkpoint_limits.hpp>`<br>`FixedPlanCheckpointLimits` | Ограничения fixed-plan codec передаются явно; это не формат runtime snapshot.<br>`FixedPlanCheckpointLimits` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |
| `<adelia/workflow/join.hpp>`<br>`JoinBounds`, `JoinEvaluationResult`, `JoinEvaluator`, `JoinMember`, `JoinMemberObservation`, `JoinMemberProjection`, `JoinObservationBatch`, `JoinProjection`, `JoinScopeRef` | Чистая J0-проекция одного pinned frontier и epoch; Released/Indeterminate не означает успех.<br>`JoinEvaluator::evaluate, JoinScopeRef, участники, batch наблюдений, проекция, лимиты` | [5.4](05-workflows.md#54-завершение-ожидания-и-успех-результата) |
| `<adelia/workflow/checkpoint_codec.hpp>` | Версионированный fixed-plan codec с лимитами и точной привязкой к начальному плану; не выполняет работы.<br>`encode_fixed_plan_checkpoint, decode_fixed_plan_checkpoint` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |

`WorkflowIrValidator::validate_plan` проверяет черновик по одной точной
неизменяемой версии определения workflow. `validate_preconditions` проверяет
внутреннюю согласованность ссылок на план и границу исполнения; текущее состояние
координатора не читает и CAS не выполняет. Координатор проверяет ожидаемые ссылки
при мутации.

`LocalWorkflowCoordinator::current_plan` и `current_frontier_ref` возвращают
невладеющие ссылки на текущее состояние. Нужные идентификаторы следует
скопировать до попытки мутации, даже если она завершится отказом.
`observe_preconditions` копирует обе зафиксированные ссылки за один
сериализованный приложением вызов; копия переживает мутацию, но сама не обновляется.

## 9.10. Durable

CMake-цель: `adelia::durable`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/durable/protocol.hpp>`<br>`DurableBatch`, `DurableBatchMembership`, `DurableRecordEnvelope`, `DurableStreamHead`, `ExpectedStreamHead`, `InMemoryConformanceStore`, `MutationReceipt`, `PayloadInterpretation`, `PayloadProfilePolicy`, `ReadRequest`, `ReadResult` | CAS по head и последовательностям; неизвестный append нельзя слепо повторять. Дайджест не заменяет проверку семантики владельцем.<br>`DurableBatch, DurableRecordEnvelope, ExpectedStreamHead, MutationReceipt, InMemoryConformanceStore, read, append` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |
| `<adelia/durable/file_store.hpp>`<br>`LocalFileDurableStore`, `LocalFileRecoveryReport`, `LocalFileStoreOptions` | Recover перед read/append; один владелец журнала и связанный реестр. Нет гарантий при потере питания или нескольких процессах-писателях.<br>`LocalFileDurableStore, LocalFileStoreOptions, LocalFileRecoveryReport` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |

## 9.11. Integration

CMake-цель: `adelia::integration`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/integration/BoundedWorkflowSession.hpp>`<br>`BoundedWorkflowSession`, `SessionConfiguration`, `SessionInput`, `SessionNode`, `SessionOperationResult` | Фиксированный план вычислений без внешних эффектов, одна InFlight. Только подтверждённая парная публикация принимает кандидат состояния.<br>`open, begin_work, continue_work, inspect_work, observe_preconditions, recovery_required, конфигурация и результаты` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp); [contract](../../BOUNDED_WORKFLOW_SESSION.md) |
| `<adelia/integration/ProviderAttempt.hpp>`<br>`ProviderAttempt`, `ProviderAttemptAcceptance`, `ProviderAttemptCompletion`, `ProviderAttemptLimits`, `ProviderAttemptRequest` | Привязка запроса и удержанный ответ на стороне host; отказ hook допускает повтор доставки, исключение делает её неопределённой без повторного hook.<br>`create, accept, deliver, cancel, expire, request, state, delivery_state, retained_completion` | [coding_agent](../../../examples/developer_guide/coding_agent.cpp); [contract](../../PROVIDER_ATTEMPT.md) |

## 9.12. Агент и память

CMake-цель: `adelia::agent`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/agent/AgentFacadeNode.hpp>`<br>`AgentFacadeConfig`, `AgentFacadeNode` | Маршрутизирует публичный вход и удерживает ответ; не создаёт вложенный runtime или полномочия.<br>`AgentFacadeConfig, AgentFacadeNode::transition, AgentFacadeNode::initial_state` | [main](../../../examples/developer_guide/../static_dialogue_replay/main.cpp) |
| `<adelia/agent/memory.hpp>`<br>`FakeMemoryBackend`, `IMemoryBackend`, `MemoryRecallRequest`, `MemoryRecallResult`, `MemoryRecord`, `MemoryWriteRequest`, `MemoryWriteResult` | Запись и поиск на стороне приложения; fake хранит RAM и ищет подстроку в байтах, различает пустой ответ и недоступность.<br>`IMemoryBackend, FakeMemoryBackend, MemoryWriteRequest/Result, MemoryRecallRequest/Result, MemoryRecord` | [memory_recall](../../../examples/developer_guide/memory_recall.cpp) |
| `<adelia/agent/types.hpp>`<br>`AgentDefinition`, `AgentProjection` | Описания состава агента и доступных проекций; не реализация познания или хранилища памяти.<br>`AgentDefinition, AgentProjection` | [main](../../../examples/developer_guide/../static_dialogue_replay/main.cpp) |

## 9.13. Полномочия

CMake-цель: `adelia::authority`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/authority/time.hpp>`<br>`AuthorityTime` | Сильный тип времени полномочий; профиль определяет сравнимость, не часы runtime.<br>`AuthorityTime арифметика/сравнение` | [8.4](08-agents-and-authority.md#84-проверить-полномочия-перед-внешней-операцией) |
| `<adelia/authority/types.hpp>`<br>`AuthorityClockProfileRef`, `AuthorityDecision`, `AuthorityDefinition`, `AuthorityEvaluationContext`, `AuthorityEvidenceRecord`, `AuthorityEvidenceSourceProfileRef`, `AuthorityLease`, `AuthorityLeaseGrant`, `AuthorityPermissionRequest`, `ReachabilityProviderProfileRef` | Определение, lease, запрос, контекст, решение и evidence — отдельные записи; admitted не исполняет действие.<br>`AuthorityDefinition, AuthorityLeaseGrant/Lease, AuthorityPermissionRequest, AuthorityEvaluationContext, AuthorityDecision, типы отказов и профилей` | [8.4](08-agents-and-authority.md#84-проверить-полномочия-перед-внешней-операцией) |
| `<adelia/authority/AuthorityLedger.hpp>`<br>`AuthorityLedger` | Локальный неперемещаемый владелец leases и свидетельств; ожидаемая эпоха и монотонное время обязательны.<br>`register_authority, grant_lease, evaluate, revoke_lease, current_epoch, current_lease, evidence` | [8.4](08-agents-and-authority.md#84-проверить-полномочия-перед-внешней-операцией) |
| `<adelia/authority/PartitionSimulator.hpp>`<br>`FaultDomainDefinition`, `PartitionEvidenceRecord`, `PartitionSimulator` | Тестовая топология доступности; не сеть, консенсус или источник полномочий.<br>`register_domain, connect, disconnect, can_reach, observe_reachability, evidence` | [8.4](08-agents-and-authority.md#84-проверить-полномочия-перед-внешней-операцией) |

## 9.14. Observability

CMake-цель: `adelia::observability`.

| Заголовок и семейство | Назначение, операции и ограничения | Проверяемый путь |
| --- | --- | --- |
| `<adelia/observability.hpp>`<br>`ExportLimits`, `ReviewerBundle` | Ограниченные проекции для чтения; скрытие данных явное. Экспорт не меняет runtime и не заменяет checkpoint.<br>`export_graph_dot, export_graph_json, export_run_report_json, export_trace_json, make_reviewer_bundle, ExportLimits` | [observability](../../../examples/developer_guide/observability.cpp); [contract](../../OBSERVABILITY.md) |

## 9.15. Различай уровни результата

| Ситуация | Что означает |
| --- | --- |
| `Result<T>` success | Конкретная операция вернула значение; это не обязательно семантический успех всей задачи |
| `Result<T>` failure | Отказ конкретной операции, см. Failure.code/message/retryable; не всегда операционный сбой runtime и не гарантия отсутствия эффектов |
| `RunReport` | processed = committed + rejected; stop_reason отдельно, operational failure может оставить current step uncertain |
| Host `run_pending(max_steps)` | Обработка принятой очереди runtime без нового входа; StepLimit сохраняет очередь для явного продолжения |
| Host `advance_time_to(t)` | Продвижение собственного ManualClock через runtime; для SystemClock и произвольного IClock недоступно |
| Legacy host `deliver()` при StepLimit | `budget_exceeded` и остановка host; для сохранения прогресса и продолжения использовать rich report |
| `StepResult.progressed` | Входное событие обработано; смотреть `committed` и `rejection` отдельно |
| Coordinator `Stale` | CAS observation устарело; заново оценить допустимость точной попытки |
| Coordinator `PublicationUnknown` | Публикация могла состояться; дальнейшая мутация блокируется |
| Durable `Conflict` | Проверка identity/head/record не допускает предложенное изменение |
| Durable failed/exceptional acknowledgement | Исход append может быть неизвестен; требуется восстановить и проверить состояние, не повторять вслепую |
| Join `Released` | Ожидание закончилось в данном профиле; outcome отдельно |
| Recall `no_matches` | Успешное наблюдение отсутствия совпадений; не «память сломалась» |

`value()` и `take_value()` допустимы только при успехе, `error()` — при отказе. Неверный выбор метода бросает `std::logic_error`. `take_value()` возвращает rvalue-ссылку на содержимое; пользоваться ею после уничтожения `Result` нельзя. Не все исключения выделения памяти и пользовательского кода переводятся в `Failure`. Если присваивание бросило исключение, у `Result` остаётся корректный активный вариант. При присваивании без смены варианта его содержимое может измениться по правилам самого типа.

## 9.16. Типичные ошибки

- Узел хранит адреса получателей и топологию. Предпочитай публикацию через выходные порты; адресный черновик используй в предусмотренном для него профиле.
- Узел вызывает внешнее хранилище или HTTP, а повторное исполнение повторяет вызов. Выполняй операции провайдера в приложении и записывай результаты.
- Два runtime используют один `ManualClock`. Создай независимые часы; копирование создаёт значение без привязки, присваивание запрещено.
- Считать успех или счётчик `run_until_idle` подтверждением успешного workflow. Проверяй отчёт и итог операции: приём сообщения и фиксация перехода — разные события.
- Разыменовать результат поиска без проверки или сохранить невладеющий указатель между изменениями. Используй `find_work_state` и `current_attempt`, копируй нужные идентификаторы до изменения, затем запрашивай наблюдение заново.
- Считать устаревший результат актуальным, просто заменив CAS. Проверяй точную привязку к запуску, попытке и плану.
- Две независимые DLL содержат статически слинкованные копии D1 и пишут в один файл. Поддерживаемая конфигурация требует единого слинкованного реестра и одного владельца пространства имён журнала.
- Считать снимок в памяти или семантический журнал готовым форматом долговременного хранения. Используй явный версионируемый кодек и проверку при восстановлении.

## 9.17. Что читать в репозитории

Руководство объясняет использование. [Typed graph API](../typed-graph-api.md)
задаёт подробный контракт SDK helpers. Его исполняемые примеры и проверки —
в [каталоге примеров](../../../examples/developer_guide/README.md).

В исходном репозитории сопровождающего доступны владельцы общих гарантий:
`docs/INVARIANTS.md`, `docs/IMPLEMENTATION_STATUS.md`,
`docs/RESULT_AND_EXCEPTION_POLICY.md`, `docs/ADAPTIVE_EXECUTION.md`,
`docs/DURABLE_EXECUTION.md`, `docs/PUBLIC_API_DOCUMENTATION_POLICY.md`.
Эти документы исходного репозитория могут отсутствовать в открытом SDK,
поэтому здесь нет относительных ссылок на неэкспортированные частные документы.
Название класса или будущий план сами по себе не доказывают реализованность.
