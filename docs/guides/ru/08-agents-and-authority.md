# 8. От вычислительного графа к интеллектуальному агенту

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Предыдущая глава](07-replay-and-storage.md) · [К оглавлению](README.md) · [English](../en/08-agents-and-authority.md) · [Следующая глава](09-api-reference.md)


## 8.1. Агент как группа узлов

Агентный цикл может объединять приём задачи, планирование, память и ответ.
[static_dialogue_replay](../../../examples/static_dialogue_replay/main.cpp) задаёт
пять компонентов в [scenario.hpp](../../../examples/static_dialogue_replay/scenario.hpp).
Все они исполняются в одном runtime:

```mermaid
flowchart TB
  H[Host input] --> F[AgentFacadeNode]
  F --> U[UserInputNode]
  U --> P[PlannerStubNode]
  P --> M[FakeMemoryNode]
  M --> P
  P --> R[ResponseNode]
  R --> F
```

Фрагмент `register_dialogue_nodes` (runtime уже создан; действует
`namespace adelia::example`):

```cpp
auto result = runtime.register_node(
    NodeRegistration{
        NodeId{"agent-facade"},
        std::make_unique<AgentFacadeNode>(AgentFacadeConfig{
            PortId{"public-input"},
            PortId{"facade-to-user"},
            PortId{"internal-result"},
            NodeId{"user-input"},
            PortId{"from-facade"}})},
    AgentFacadeNode::initial_state());
```

`AgentFacadeConfig` задаёт публичный вход, внутренний выход, вход возвращаемого
результата и адрес внутреннего получателя. Фасад сохраняет состояние при
пересылке и удерживает возвращённый payload. Он не создаёт отдельный runtime
или универсального агента и не выдаёт полномочия. В этом старом примере
внутренние отправки адресные и проверяются по связям графа.

`FakeMemoryNode` — поведение учебного графа со строками в локальном состоянии.
`IMemoryBackend` / `FakeMemoryBackend` из главы 6 — отдельные host-side интерфейс
и RAM backend; они не являются этим узлом. Planner здесь заглушка, LLM не вызывается.

## 8.2. Дать узлу ограниченное представление

Полная программа с `graph_support.hpp` рядом:

```cpp
#include "graph_support.hpp"

int main() {
    using namespace adelia;
    auto graph = guide::make_text_runtime("perspective-example");
    PermittedPerspective view;
    view.id = PerspectiveId{"sensor-view"};
    view.owner = graph.sink_node_id;
    view.accessible_nodes = {graph.sink_node_id};
    view.facts = {guide::text("observed:22 C")};
    view.valid_at = 0;
    guide::checked(graph.runtime->set_perspective(graph.sink_node_id, view));
    const auto node = guide::checked(graph.runtime->inspect_node(graph.sink_node_id));
    const auto historical = guide::checked(graph.runtime->historical_perspective(
        graph.sink_node_id, node.through_journal_sequence));
    const auto system = guide::checked(graph.runtime->reconstruct_system(
        {graph.sink_node_id}, node.through_journal_sequence));
    guide::require(node.state.perspective == view, "perspective not retained");
    guide::require(historical.perspective == view, "historical perspective differs");
    guide::require(system.represented_nodes.size() == 1U &&
        system.represented_nodes.front().perspective == view, "system projection differs");
}
```

Callback получает копию `input.perspective`: факты и доступные ссылки узлов,
заданные приложением. Включение факта не доказывает его истинность. Список
`accessible_nodes` не открывает произвольное чтение соседних состояний.
`set_perspective` вызывается на sealed runtime между переходами и записывается
в журнал. `historical_perspective` и `reconstruct_system` — операторские
наблюдения на включительной границе журнала; они не передаются поведению автоматически.

## 8.3. Собственный coding-agent цикл

[coding_agent.cpp](../../../examples/developer_guide/coding_agent.cpp) исправляет
`calculator.py` и проверяет результат. Основные типы и фрагменты ниже находятся
в анонимном namespace этого файла; их контекст — полный исполняемый пример.

```cpp
struct State {
    char phase{'I'}; // Initial, Model, Tool, Done or Stopped.
    unsigned decisions{0};
    bool tests_passed{false};
    char pending{'-'};
    std::string context;
};
```

`I` — начальное состояние, `M` — ожидание решения модели, `T` — результата
инструмента, `D` — завершено, `S` — остановлено. `decisions` ограничен восемью,
`context` — 16384 байтами. `tests_passed` сбрасывается при изменении файла.
`pending` различает чтение, изменение и тест. Состояние кодируется отдельно
от входного события и исходящей команды.

```mermaid
%%{init: {"sequence": {"actorMargin":20,"width":90,"diagramMarginX":8}}}%%
sequenceDiagram
  participant H as Host
  participant C as Controller
  participant O as Outbox
  H->>C: event
  C->>O: request
  O-->>H: Запрос из состояния outbox
  H->>C: recorded result
```

В конце `Controller::transition`:

```cpp
NodeTransitionOutput output;
output.next_state = payload(encode(next), state_schema_ref);
output.emit("request", payload(std::move(command), command_schema_ref));
return Result<NodeTransitionOutput>::success(std::move(output));
```

Контроллер предлагает состояние и сообщение через локальный `request`; он
не вызывает модель и инструменты. `Loop` связывает этот выход с `outbox.in`
и регистрирует там `TextSink`. Метод `send` подаёт событие и требует два commit:
контроллер и outbox; затем читает зафиксированный запрос. Фиксация в runtime
не даёт полномочий на внешний эффект: перед вызовом инструмента их проверяет host.

В `recorded()` приложение подставляет пять решений вместо живой модели:

```cpp
Loop loop;
FakeTools tools;
const std::vector<Proposal> model{
    {"read_file", "calculator.py", "", ""}, {"run_tests", "", "", ""},
    {"replace_text", "calculator.py", "return a - b", "return a + b"},
    {"run_tests", "", "", ""}, {"finish", "", "", "fixed and tested"}};
auto command = loop.send("START");
for (const auto& chosen : model) {
    require(command.rfind("MODEL ", 0) == 0U, "expected another model request");
    command = loop.send(frame("DECISION", chosen));
    if (chosen.action != "finish") {
        require(command == frame("TOOL", chosen), "authorized proposal changed");
        command = loop.send(tools.invoke(chosen));
    }
}
```

Полный класс `Loop` из того же файла показывает настройку портов, привязку
`request`, регистрацию outbox и обратную подачу события. `Controller`, `State`,
`payload` и schema refs определены выше в полном исходнике:

```cpp
class Loop {
public:
    Loop() {
        using namespace adelia;
        GraphBuilder graph;
        const auto event_schema = checked(graph.add_schema({event_schema_ref.id, event_schema_ref.version}));
        const auto state_schema = checked(graph.add_schema({state_schema_ref.id, state_schema_ref.version}));
        const auto command_schema = checked(graph.add_schema({command_schema_ref.id, command_schema_ref.version}));
        const auto controller_node = checked(graph.add_node(NodeId{"controller"}, {"coding-loop", state_schema}));
        const auto outbox_node = checked(graph.add_node(NodeId{"outbox"}, {"host-request", command_schema}));
        m_controller_node_id = controller_node.id();
        m_outbox_node_id = outbox_node.id();
        m_controller_event_in_id = checked(graph.add_external_input(controller_node, "event", event_schema)).id();
        const auto controller_request_out = checked(graph.add_output(controller_node, "request", command_schema));
        const auto outbox_in = checked(graph.add_input(outbox_node, "in", command_schema));
        checked(graph.connect(LinkId{"controller-host"}, controller_request_out, outbox_in));
        m_runtime = std::make_unique<DeterministicRuntime>(checked(graph.build()),
            RuntimeInstanceId{"coding-agent"}, std::make_shared<ManualClock>(0));
        checked(m_runtime->register_node({controller_node.id(), std::make_unique<Controller>(),
            {{controller_request_out.local_key(), controller_request_out.id(), false}}}, payload(encode({}), state_schema_ref)));
        checked(m_runtime->register_node({outbox_node.id(), std::make_unique<guide::TextSink>()},
            payload("", command_schema_ref)));
        checked(m_runtime->seal());
    }
    std::string send(std::string event) {
        checked(m_runtime->submit(adelia::SignalDraft::for_ingress(
            m_controller_node_id, m_controller_event_in_id, payload(std::move(event), event_schema_ref))));
        const auto result = m_runtime->run(4);
        require(result.committed == 2U && result.rejected == 0U &&
            result.stop_reason == adelia::RunStopReason::Idle, "loop event refused");
        return checked(m_runtime->inspect_node(m_outbox_node_id)).state.state.as_string();
    }
    std::uint64_t revision() const {
        return checked(m_runtime->inspect_node(m_controller_node_id)).state.revision;
    }
private:
    std::unique_ptr<adelia::DeterministicRuntime> m_runtime;
    adelia::NodeId m_controller_node_id;
    adelia::NodeId m_outbox_node_id;
    adelia::PortId m_controller_event_in_id;
};
```

Прочитать файл → получить падающий тест → исправить → повторить тест → finish.
`FakeTools` проверяет допустимость предложения и возвращает `RESULT` с
наблюдением. `ProviderAttempt` связывает один локальный ответ, не разрешая
операцию сам по себе. Контроллер проверяет соответствие события текущей фазе,
разрешённые инструменты и пути, счётчик решений, размер полей и контекста.
Преждевременный finish и исчерпание бюджета останавливают цикл; `RESULT`
вне фазы ожидания инструмента отклоняется.

В учебной программе host обменивается запросами и результатами последовательно.
Протокол `RESULT` не содержит идентификатора запроса или попытки: запоздалый
результат прежнего инструмента может оказаться неотличим от текущего, если
контроллер уже ждёт следующий инструмент. Для асинхронных инструментов нужна
явная привязка к запросу и попытке на границе host и в протоколе результата.
Одна проверка фазы такую привязку не обеспечивает.

```text
recorded model calls=5; fake tool calls=4; network calls=0
```

Для запуска используй CTest selector главы 1 с `coding_agent`. По умолчанию
работают fake tools без сети. `--stdio` принимает внешний host по
[протоколу](../../../examples/developer_guide/README.md#external-host-protocol).
Чтобы заменить поставщика решений, host преобразует ответ своей модели в
`DECISION`, проверяет разрешённые операции и возвращает `RESULT`; C++-контроллер
остаётся прежним. Это ограниченная политика примера, не OS sandbox или общий
контроль эффектов A5/A5b.

### Запуск с Bonsai 2

Для живой проверки есть [Python-оболочка](../../../examples/developer_guide/run_bonsai_coding_agent.py).
Она сначала проверяет `/v1/models` локального сервера, затем передаёт его
предложения C++-контроллеру через `--stdio`. Инструменты работают с двумя
созданными оболочкой учебными файлами. `replace_text` меняет один фрагмент,
а `run_tests` действительно проверяет функцию сложения. Перед исполнением
разрешена только ограниченная арифметическая форма функции; произвольные
импорты и вызовы отклоняются. Сетевой вызов не попадает в callback runtime.

Конфигурация остаётся в игнорируемом `.adelia-local/model-providers.json`;
идентификатор модели должен совпасть с объявленным сервером. Отсутствие
настройки или сервера означает `Unavailable/Skipped`, а не отказ runtime.
Зависимости — Python 3.10+ и работающий локальный сервер; для обычного CTest
они не нужны. [Команды запуска](../../../examples/developer_guide/README.md#optional-bonsai-2-run)
и ограничения заданы рядом с исходниками. В журналы попадают контрольные суммы,
идентификаторы привязки, длительность и usage, без сырых ответов модели.


## 8.4. Проверить полномочия перед внешней операцией

Предложение модели, локальный допуск и выполнение — три разных шага. Полная
программа ниже повторяет конструкции `authority_tests.cpp`: lease эпохи 1,
обновление до 2, отказ старому запросу, сетевое разделение и отзыв. Положи
`graph_support.hpp` рядом; линкуй `adelia::standard_nodes` и `adelia::authority`.

```cpp
#include "graph_support.hpp"
#include <adelia/authority.hpp>

int main() {
    using namespace adelia;
    using guide::checked;
    using guide::require;
    const AuthorityId authority_id{"deploy"};
    const AuthorityOperationId operation_id{"deploy"};
    const FaultDomainId control_domain{"control"}, worker_domain{"worker"};
    AuthorityLedger ledger{AuthorityLedgerId{"ledger-example"}};
    checked(ledger.register_authority({authority_id, operation_id, control_domain}, AuthorityTime{0}));
    PartitionSimulator topology{PartitionTopologyId{"topology-example"}};
    checked(topology.register_domain({control_domain, std::nullopt}, AuthorityTime{0}));
    checked(topology.register_domain({worker_domain, control_domain}, AuthorityTime{0}));
    checked(topology.connect(control_domain, worker_domain, AuthorityTime{1}));
    const auto first = checked(ledger.grant_lease({authority_id, AuthorityHolderId{"session"},
        worker_domain, AuthorityScopeId{"service"}, 0, AuthorityTime{10}, AuthorityTime{30}}, AuthorityTime{10}));
    auto request = [&](const AuthorityLease& lease, const char* id) {
        return AuthorityPermissionRequest{AuthorityRequestId{id}, 1, lease.ledger, lease.authority,
            operation_id, lease.holder, lease.holder_fault_domain, lease.id, lease.epoch, lease.scope};
    };
    const auto allowed = checked(ledger.evaluate(request(first, "first"),
        checked(topology.observe_reachability(worker_domain, AuthorityTime{10}))));
    require(allowed.admitted() && first.epoch == 1, "initial lease failed");
    const auto second = checked(ledger.grant_lease({authority_id, first.holder, worker_domain,
        first.scope, first.epoch, AuthorityTime{12}, AuthorityTime{40}}, AuthorityTime{12}));
    require(second.epoch == 2, "renewal did not rotate epoch");
    const auto stale = checked(ledger.evaluate(request(first, "old"),
        checked(topology.observe_reachability(worker_domain, AuthorityTime{13}))));
    require(stale.reason == AuthorityRejectionReason::stale_epoch, "old epoch admitted");
    require(checked(ledger.evaluate(request(second, "current"),
        checked(topology.observe_reachability(worker_domain, AuthorityTime{13})))).admitted(), "current lease rejected");
    checked(topology.disconnect(control_domain, worker_domain, AuthorityTime{14}));
    const auto partitioned = checked(ledger.evaluate(request(second, "partition"),
        checked(topology.observe_reachability(worker_domain, AuthorityTime{14}))));
    require(partitioned.reason == AuthorityRejectionReason::authority_domain_unreachable, "partition ignored");
    checked(ledger.revoke_lease(authority_id, second.epoch, AuthorityTime{15}));
    require(!ledger.current_lease(authority_id), "revoked lease retained");
}
```

При успехе программа завершается с кодом 0 без вывода. `AuthorityTime` — отдельный
тип с профилем интерпретации времени, не `LogicalTime` runtime. Ledger хранит
определения, leases, эпохи и evidence в процессе. Simulator моделирует
доступность доменов; это не наблюдение реальной сети и не источник полномочий.
`admitted()` не выполняет действие. Реальное приложение должно отдельно
контролировать путь эффекта, свежесть, fencing и reconciliation. Общий контроль
физических эффектов, распределённый консенсус и exactly-once не входят в beta.1.

## 8.5. Дальнейшие исследования

Собственные агентные циклы доступны уже на текущей основе. Circuit-Flow,
локальные контексты и управляемое развитие архитектур остаются исследовательскими
направлениями из [README поставки SDK](../../../README-RU.md).
Они не обязательны для исполнения этого учебного цикла.
