# 2. Первый граф: сообщение, состояние, результат

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Предыдущая глава](01-introduction.md) · [К оглавлению](README.md) · [English](../en/02-first-graph.md) · [Следующая глава](03-ports-and-payload.md)

Наша задача — из `hello adelia` получить `HELLO ADELIA`. Два узла, `upper`
и `second`, используют одну функцию перевода ASCII-букв в верхний регистр
и отправляют результаты одному приёмнику. Функция преобразует только
ASCII-символы `a`–`z`; смену регистра Unicode она не поддерживает. Во втором
экземпляре получателем становится `alarm` вместо `display`. Форма графа
и функция преобразования сохраняются.

### Первый экземпляр: display

```mermaid
flowchart TB
  I["host ingress"] --> U["upper.in → uppercase → upper.result"]
  I --> S["second.in → uppercase → second.result"]
  U --> D["display.in"]
  S --> D
```

### Второй экземпляр: alarm

```mermaid
flowchart TB
  I["host ingress"] --> U["upper.in → uppercase → upper.result"]
  I --> S["second.in → uppercase → second.result"]
  U --> D["alarm.in"]
  S --> D
```

## 2.1. Полная работающая программа

Сохрани этот код рядом с [graph_support.hpp](../../../examples/developer_guide/graph_support.hpp).
Он совпадает с [hello_graph.cpp](../../../examples/developer_guide/hello_graph.cpp).
`demonstrate` строит новый экземпляр для каждого получателя. `checked` извлекает
значение `Result` или бросает исключение, `require` проверяет условие примера,
`text` создаёт учебный строковый payload, `TextSink` сохраняет последний вход.
Это помощники примера, не устанавливаемый API.

```cpp
#include "graph_support.hpp"

#include <iostream>

namespace {

std::string uppercase(const std::string& input) {
    auto result = input;
    for (auto& character : result) if (character >= 'a' && character <= 'z') {
        character = static_cast<char>(character - 'a' + 'A');
    }
    return result;
}

void demonstrate(const char* recipient) {
    using namespace adelia;
    using namespace adelia::standard_nodes;
    using guide::checked;
    GraphBuilder graph;
    const auto text_schema = checked(graph.add_schema({SchemaId{"guide.text"}, 1}));
    const GraphNodeSpec operation{"uppercase", text_schema};
    const auto upper_node = checked(graph.add_node(NodeId{"upper"}, operation));
    const auto second_node = checked(graph.add_node(NodeId{"second"}, operation));
    const auto sink_node = checked(graph.add_node(NodeId{recipient}, {"sink", text_schema}));
    const auto upper_in = checked(graph.add_external_input(upper_node, "in", text_schema));
    const auto second_in = checked(graph.add_external_input(second_node, "in", text_schema));
    const auto upper_result_out = checked(graph.add_output(upper_node, "result", text_schema));
    const auto second_result_out = checked(graph.add_output(second_node, "result", text_schema));
    const auto sink_in = checked(graph.add_required_input(sink_node, "in", text_schema));
    checked(graph.connect(LinkId{"first-sink"}, upper_result_out, sink_in));
    checked(graph.connect(LinkId{"second-sink"}, second_result_out, sink_in));
    DeterministicRuntime runtime(checked(graph.build()), RuntimeInstanceId{"hello"},
                                 std::make_shared<ManualClock>(0));
    checked(register_typed_transform<std::string, std::string>(
        runtime, graph, upper_in, upper_result_out, uppercase, guide::text("")));
    checked(register_typed_transform<std::string, std::string>(
        runtime, graph, second_in, second_result_out, uppercase, guide::text("")));
    checked(runtime.register_node({sink_node.id(), std::make_unique<guide::TextSink>()}, guide::text("")));
    checked(runtime.seal());
    for (const auto& endpoint : {std::make_pair(upper_node.id(), upper_in.id()),
                                 std::make_pair(second_node.id(), second_in.id())}) {
        checked(runtime.submit(SignalDraft::for_ingress(
            endpoint.first, endpoint.second, guide::text("hello adelia"))));
    }
    const auto report = runtime.run();
    guide::require(report.committed == 4U && report.rejected == 0U, "graph did not commit four steps");
    const auto result = checked(runtime.inspect_node(sink_node.id()));
    guide::require(result.state.state.as_string() == "HELLO ADELIA", "unexpected sink result");
    guide::require(upper_result_out.id() != second_result_out.id(), "local keys collided");
    auto wrong_payload = guide::text("wrong revision");
    wrong_payload.version = 2;
    guide::require(!decode_payload<std::string>(wrong_payload, {text_schema.id, text_schema.version}), "wrong codec revision accepted");
    std::cout << recipient << ": " << result.state.state.as_string() << "; committed=4\n";
}

}  // namespace

int main() try {
    demonstrate("display");
    demonstrate("alarm");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

Ожидаемый вывод:

```text
display: HELLO ADELIA; committed=4
alarm: HELLO ADELIA; committed=4
```

Цикл `submit` отправляет **два** сообщения. Каждый transform выполняет один
переход и отправляет результат приёмнику; приёмник выполняет ещё два перехода.
Итого четыре commit. Оба выхода имеют ключ `result`, но разные глобальные
`PortId`. `uppercase` не знает получателей. Во втором графе меняется идентичность
получателя; два преобразующих узла по-прежнему связаны с одним приёмником,
реализация функции остаётся прежней.

`add_external_input` разрешает внешний вход, `add_required_input` требует
внутреннюю связь. Handles принадлежат своему builder. `register_typed_transform`
проверяет полный fingerprint, порты и затем передаёт адаптер и начальное состояние
runtime через `register_node`. Он не вызывает `seal` или `run` и не сохраняет
builder. После `seal` приложение подаёт входы; незаданное время означает текущие
логические часы. Явный `0` всегда остаётся нулём.

Имена следуют [Graph Naming Convention](../typed-graph-api.md#graph-object-naming-conventions).
Ручная регистрация и её стоимость настройки описаны в [typed API guide](../typed-graph-api.md).

## 2.2. Что здесь происходит

1. `SystemDefinition` описывает топологию без исполнителей. `GraphValidator` проверяет допустимость и создаёт `ValidatedSystemDefinition` с fingerprint.
2. `register_typed_transform` выводит привязку и вызывает `register_node`, который передаёт runtime владение behavior и начальным состоянием. `seal` проверяет готовность графа; после него нельзя просто дописать новую ноду.
3. `submit` проверяет внешний вход и создаёт упорядоченный сигнал. Это не доказательство успешного исполнения ноды.
4. Runtime вызывает `transition` для одного готового сообщения. Нода возвращает предложение, не меняет напрямую память соседей.
5. Runtime проверяет порт, схему, вместимость mailbox, budgets и применяет допустимое изменение.
6. `inspect_node` возвращает отдельную операторскую копию одной ноды и её очереди. Behavior не получает такой доступ к чужому состоянию.

`run()` возвращает RunReport: `processed` — завершённые наблюдаемые шаги,
`committed` и `rejected` разделены. Четыре commit в этом графе означают два
преобразования и две обработки приёмника. Само принятие входа через submit
ещё не означает, что нода была исполнена. Старый `run_until_idle` остаётся
адаптером, чей счётчик включает отказы; новый код предпочитает `run()`.

## 2.3. Зачем предложение вместо прямой мутации

Представь, что обработчик увеличил счётчик, а затем выяснилось, что у принимающего узла заполнен mailbox. Если бы обработчик менял состояние прямо в runtime, пришлось бы откатывать произвольный пользовательский код. Поэтому он получает копию локального состояния и возвращает `next_state` и предложения сообщений. Runtime проверяет их перед применением. При этом C++-код не изолирован: запись через `fwrite`, реальный HTTP-запрос или другая необратимая операция внутри callback не отменяются при отклонении перехода.

## 2.4. Как увидеть отказ и незавершённую работу

[run_report.cpp](../../../examples/developer_guide/run_report.cpp) принимает
обычный вход, вход с ожидаемым отказом и будущий вход. После двух шагов отчёт
показывает `processed=2`, `committed=1`, `rejected=1`, `FuturePending`.
Приём входов не сделал все три перехода успешными. До t=1000 будущая работа
не готова; pause запрещает автоматический run даже после продвижения часов.

Пример отдельно проверяет `run(0)` и исчерпание step limit. Если последний
разрешённый шаг опустошил очередь, причина остановки — `Idle`, а не `StepLimit`.
При `OperationalFailure` смотри `operational_failure` и
`current_step_uncertain`: такой отчёт не гарантирует откат последнего шага.
