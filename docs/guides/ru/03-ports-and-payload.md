# 3. Порты, payload и переиспользование нод

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Предыдущая глава](02-first-graph.md) · [К оглавлению](README.md) · [English](../en/03-ports-and-payload.md) · [Следующая глава](04-time-and-sensors.md)


## 3.1. От значения до получателя

Поведение публикует данные через свой локальный выход. Приложение связывает
выход с глобальным портом, а граф выбирает получателей. Поэтому один фильтр
можно подключить к экрану, предупреждению или обоим без изменения алгоритма.
Fan-out создаёт несколько упорядоченных доставок, не несколько потоков.

```mermaid
flowchart TB
  V["C++ value"] --> C["PayloadCodec / encode_payload"]
  C --> P["TypedPayload: schema, revision, bytes"]
  P --> E["emit: local output key"]
  E --> B["OutputPortBinding: global output"]
  B --> L["Graph links → recipient input"]
  L --> D["decode_payload → C++ value"]
```

## 3.2. Построение и проверка графа

Фрагмент из `main` [temperature_sensor.cpp](../../../examples/developer_guide/temperature_sensor.cpp),
после `using namespace adelia; using namespace adelia::standard_nodes; using guide::checked;`:

```cpp
GraphBuilder graph;
const auto temperature_schema = checked(graph.add_schema({SchemaId{"guide.temperature-milli-celsius"}, 1}));
const auto count_schema = checked(graph.add_schema({SchemaId{"guide.count"}, 1}));
const auto sensor_node = checked(graph.add_node(NodeId{"sensor"}, {"sensor", count_schema}));
const auto display_node = checked(graph.add_node(NodeId{"display"}, {"display", count_schema}));
const auto alarm_node = checked(graph.add_node(NodeId{"alarm"}, {"threshold", count_schema}));
const auto sensor_in = checked(graph.add_external_input(sensor_node, "in", temperature_schema));
const auto sensor_sample_out = checked(graph.add_output(sensor_node, "sample", temperature_schema));
const auto display_in = checked(graph.add_input(display_node, "in", temperature_schema));
const auto alarm_in = checked(graph.add_input(alarm_node, "in", temperature_schema));
checked(graph.connect(LinkId{"display"}, sensor_sample_out, display_in));
checked(graph.connect(LinkId{"alarm"}, sensor_sample_out, alarm_in));
```

`add_schema` возвращает `SchemaDescriptor`: идентификатор и ревизию описания.
`SchemaRef` — ссылка на ту же пару при работе с кодеком. `_schema` и
`_schema_ref` различают эти роли. `NodeId` и `PortId` — разные strong types.
Локальный ключ `sample` разрешается внутри регистрации конкретного узла;
`sensor_sample_out.id()` — глобальный идентификатор выхода в графе.

`GraphBuilder` создаёт обычный `SystemDefinition`; `build` возвращает проверенный
граф с fingerprint. Он не создаёт исполнителей. Следующий отдельный проверочный
фрагмент требует `graph_support.hpp` и `using namespace adelia;` внутри `main`:

```cpp
GraphBuilder graph;
const auto text_schema = guide::checked(graph.add_schema({SchemaId{"text"}, 1}));
const auto count_schema = guide::checked(graph.add_schema({SchemaId{"count"}, 1}));
const auto source_node = guide::checked(graph.add_node(NodeId{"source"}, {"source", text_schema}));
const auto sink_node = guide::checked(graph.add_node(NodeId{"sink"}, {"sink", count_schema}));
const auto source_out = guide::checked(graph.add_output(source_node, "out", text_schema));
const auto sink_in = guide::checked(graph.add_input(sink_node, "in", count_schema));
guide::require(!graph.connect(LinkId{"incompatible"}, source_out, sink_in), "incompatible ports connected");
```

## 3.3. Кодирование, декодирование и ошибки

Полная небольшая программа ниже использует учебные `graph_support.hpp` и
[temperature.hpp](../../../examples/developer_guide/temperature.hpp) рядом с `main.cpp`.
При успехе она завершается с кодом 0 без вывода; неверная схема, ревизия,
диапазон и размер должны быть отклонены.

```cpp
#include "graph_support.hpp"
#include "temperature.hpp"

int main() {
    using namespace adelia;
    using namespace adelia::standard_nodes;
    const SchemaRef text_schema_ref{SchemaId{"guide.text"}, 1};
    const auto text_payload = guide::checked(encode_payload(std::string{"hello"}, text_schema_ref, 32));
    guide::require(guide::checked(decode_payload<std::string>(text_payload, text_schema_ref, 32)) == "hello", "text roundtrip");
    const SchemaRef temperature_schema_ref{SchemaId{"guide.temperature-milli-celsius"}, 1};
    const auto sample_payload = guide::checked(encode_payload(guide::Temperature{22500}, temperature_schema_ref, 8));
    guide::require(guide::checked(decode_payload<guide::Temperature>(sample_payload, temperature_schema_ref, 8)).milli_celsius == 22500, "temperature roundtrip");
    guide::require(!decode_payload<guide::Temperature>(sample_payload, {temperature_schema_ref.id, 2}, 8), "wrong revision accepted");
    guide::require(!decode_payload<guide::Temperature>(sample_payload, {SchemaId{"other"}, 1}, 8), "wrong schema accepted");
    guide::require(!encode_payload(guide::Temperature{-273151}, temperature_schema_ref, 8), "invalid range accepted");
    guide::require(!encode_payload(guide::Temperature{22500}, temperature_schema_ref, 7), "short bound accepted");
}
```

Обёртки проверяют схему, ревизию и размер. Кодек проверяет содержимое. Встроенный
строковый кодек хранит произвольные байты, не проверяет UTF-8. `int64_t` кодируется
восемью байтами big-endian. Само имя схемы не делает произвольные байты корректными.

## 3.4. Собственный DTO

Полный заголовок `temperature.hpp` (учебный тип, не часть API библиотеки):

```cpp
#pragma once

#include <adelia/typed_nodes.hpp>

namespace guide {

struct Temperature {
    std::int64_t milli_celsius;
};

}  // namespace guide

namespace adelia::standard_nodes {

template <>
struct PayloadCodec<guide::Temperature> {
    static Result<std::vector<std::uint8_t>> encode(const guide::Temperature& sample, std::size_t bound) {
        if (sample.milli_celsius < -273150 || sample.milli_celsius > 1000000) {
            return Result<std::vector<std::uint8_t>>::failure(
                {FailureCode::invalid_argument, "temperature outside example schema range", false});
        }
        return PayloadCodec<std::int64_t>::encode(sample.milli_celsius, bound);
    }
    static Result<guide::Temperature> decode(const std::vector<std::uint8_t>& bytes, std::size_t bound) {
        auto decoded = PayloadCodec<std::int64_t>::decode(bytes, bound);
        if (!decoded) return Result<guide::Temperature>::failure(decoded.error());
        if (decoded.value() < -273150 || decoded.value() > 1000000) {
            return Result<guide::Temperature>::failure(
                {FailureCode::invalid_argument, "temperature outside example schema range", false});
        }
        return Result<guide::Temperature>::success({decoded.value()});
    }
};

}  // namespace adelia::standard_nodes
```

Диапазон — от −273150 до 1000000 тысячных градуса; точность 0.001°C. Проверяется
точная длина восемь байтов, поэтому лишний хвост не принимается. Не копируй сырую
память структуры между ABI: выравнивание и порядок байтов могут различаться.

## 3.5. Поведение и публикация

Полный класс из `temperature_sensor.cpp`, после включения обоих учебных заголовков:

```cpp
class TemperatureNode final : public adelia::INodeBehavior {
public:
    TemperatureNode(bool publish, bool alert) : m_publish(publish), m_alert(alert) {}
    adelia::Result<adelia::NodeTransitionOutput> transition(
        const adelia::NodeTransitionInput& input) const override {
        using namespace adelia;
        using namespace adelia::standard_nodes;
        if (input.delivered_messages.size() != 1U) return Result<NodeTransitionOutput>::failure(
            {FailureCode::invalid_argument, "one temperature required", false});
        auto sample = decode_payload<guide::Temperature>(input.delivered_messages.front().payload,
            {SchemaId{"guide.temperature-milli-celsius"}, 1}, 8);
        if (!sample) return Result<NodeTransitionOutput>::failure(sample.error());
        auto count = decode_payload<std::int64_t>(input.local_state, {SchemaId{"guide.count"}, 1}, 8);
        if (!count) return Result<NodeTransitionOutput>::failure(count.error());
        NodeTransitionOutput output;
        output.next_state = guide::checked(encode_payload(
            count.value() + (!m_alert || sample.value().milli_celsius > 28000 ? 1 : 0),
            {SchemaId{"guide.count"}, 1}, 8));
        if (m_publish) output.emit("sample", input.delivered_messages.front().payload);
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
private:
    bool m_publish;
    bool m_alert;
};
```

`input` заимствован на время синхронного callback. Узел декодирует одно сообщение
и своё состояние-счётчик, предлагает следующее состояние и вызывает `emit` с
ключом `sample`. Возвращённый успех ещё не фиксирует это предложение.

В `main`, после создания runtime, регистрируется привязка выхода:

```cpp
const auto count_state = checked(encode_payload(std::int64_t{0}, {count_schema.id, 1}, 8));
checked(runtime.register_node({sensor_node.id(), std::make_unique<TemperatureNode>(true, false),
    {{"sample", sensor_sample_out.id(), false}}}, count_state));
```

Третье поле `OutputPortBinding` запрещает несвязанный выход. Runtime проверяет
владельца порта, схему, связи, mailbox и budgets. Адресные drafts — отдельный
низкоуровневый путь; их нельзя смешивать с emissions одного предложения.

## 3.6. Внешний вход и готовые адаптеры

После регистрации всех трёх поведений и `seal` тот же `main` подаёт измерения:

```cpp
const std::array<std::int64_t, 3> samples{{21000, 22500, 29000}};
for (std::size_t index = 0; index < samples.size(); ++index) {
    checked(runtime.submit(SignalDraft::for_ingress(sensor_node.id(), sensor_in.id(),
        checked(encode_payload(guide::Temperature{samples[index]}, {temperature_schema.id, 1}, 8)),
        static_cast<LogicalTime>(index) * 1000)));
}
```

`SignalDraft::for_ingress` только создаёт структуру; admission и идентичность
события принадлежат `submit`. Незаданное время означает текущие часы, явный `0`
остаётся нулём. Порты и схемы объявления не заменяют проверки приёма.

Для обычной функции используй `register_typed_transform<In, Out>` или
`make_typed_transform` с ручной регистрацией. Callable возвращает `Out` или
`Result<Out>` и должен быть копируемым согласно `std::function`. Move-only DTO
поддерживаются. Адаптер выполняет decode/call/encode, проверяет bounds, но не
ограничивает внутренние выделения памяти функции и не прерывает её по wall-clock.
Прямые codec/factory вызовы могут бросать исключения; callback не является песочницей.

Полные контракты: [typed API](../typed-graph-api.md),
[starter components](../../../examples/developer_guide/starter_components.cpp) и
[standard node consumer](../../../examples/standard_node_consumer/main.cpp).
