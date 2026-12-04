# 4. Логическое время: термометр и долгие операции

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Предыдущая глава](03-ports-and-payload.md) · [К оглавлению](README.md) · [English](../en/04-time-and-sensors.md) · [Следующая глава](05-workflows.md)

## 4.1. Время — это вход модели

Обычный `sleep_for(5s)` блокирует поток. Это непригодно для детерминированной ноды, которую хочется быстро тестировать и воспроизводить. `ManualClock` хранит логическое время; host меняет его через runtime. Он не является фоновым таймером. `SystemClock` даёт фактическое steady-clock время, но не превращает runtime в автономный планировщик.

```text
Логическое t, ms:   0       1000                  4999 5000
                   |---------|----------------------|----|
                   start     heartbeat              wait result ready
```

Программа может пройти этот интервал без ожидания пяти реальных секунд. При `run_until_idle` выбираются только готовые сообщения; будущее событие не заставляет часы двигаться автоматически. Каждый активный runtime имеет собственный mutable ManualClock; нельзя привязывать один объект к двум продолжающимся runtime.

При работе через `EmbeddedGraphHost` время продвигают методом
`host.advance_time_to(t)`, а уже принятые сообщения исполняют через
`host.run_pending(max_steps)`. Новый вход для этого не нужен. `host.drain()`
обслуживает очередь host-managed компонентов. С `SystemClock` или собственным
`IClock` достаточно `run_pending`: host не меняет такие часы. Полный пример —
[embedded_graph_host](../../../examples/embedded_graph_host/main.cpp).

## 4.2. Термометр

Задача: имитировать три измерения и предупредить об одном превышении 28°C. Пусть входы приходят в t=0, 1000 и 2000 мс. Для фильтрации и проверки порога можно использовать преобразования и предикаты из главы 3; датчик имитирует приложение.

Полная программа
[temperature_sensor.cpp](../../../examples/developer_guide/temperature_sensor.cpp)
использует DTO и кодек из главы 3. Источник публикует каждое измерение на выходе `sample`,
а runtime доставляет его экрану и пороговому компоненту. Пример проверяет
отсутствие ранней доставки, три получения экраном и одно предупреждение.

Ожидаемая учебная трасса термометра:

```text
t=0: 21.0 C OK
t=1000: 22.5 C OK
t=2000: 29.0 C ALERT
```

Кодек отклоняет некорректное значение до `submit`. Непринятое измерение не попадает в узел. Перед доставкой каждого следующего измерения пример проверяет, что оно не пришло раньше времени.

## 4.3. Длительная работа: пять секунд без sleep в callback

Представим поиск данных или переиндексацию. Host принимает запрос, запоминает его identity, моделирует готовый результат при t=5000. Независимый heartbeat поступает при t=1000. Runtime не выполняет реальную пятисекундную работу внутри transition.

В [logical_time.cpp](../../../examples/developer_guide/logical_time.cpp)
host заранее подаёт fake completion и heartbeat с `deliver_at`. В t=1000
heartbeat обрабатывается, в t=4999 готовой работы нет, в t=5000 принимается
результат. Программа исполняется без sleep и реальной сети.

Этот пример моделирует **доставку заранее подготовленного результата**. Сам поиск в нём не выполняется. В реальном приложении внешняя рабочая задача может закончиться раньше или позже; приложение проверит идентификатор запроса или попытки, время и актуальность результата, запишет наблюдение и подаст сигнал. Пока задача не завершилась, выдавать её результат в t=5000 нельзя. Логическая метка времени не подтверждает, что вычисление завершилось в реальном времени.

Ожидаемый вывод:

```text
t=0: job submitted
t=1000: heartbeat processed
t=4999: search still pending
t=5000: search result accepted
```

Настоящий worker может работать отдельно, но не должен мутировать runtime из
другого потока: host сериализует доставку. Учебные программы используют только
виртуальное время; режима `--real-time` у них нет.

## 4.4. Где здесь deadline?

`ExecutionBudget::deadline` — логическая граница, которую runtime проверяет до/после transition. Это не watchdog, не гарантированное прерывание callback и не per-request timeout для внешнего HTTP. У fake provider отдельный deadline. На timeout допустимо завершить наблюдение как timeout/unknown, а затем отклонить поздний ответ; нельзя заключать, что внешнее действие не произошло.

Следующий шаг — добавить координатор, чтобы пятисекундная работа имела отдельную identity, состояния и проверяемое завершение.

## 4.5. Проверка времени кодом

Полная программа [logical_time.cpp](../../../examples/developer_guide/logical_time.cpp), с `graph_support.hpp` рядом:

```cpp
#include "graph_support.hpp"

#include <iostream>

int main() try {
    auto graph = guide::make_text_runtime("logical-time");
    guide::submit(graph, "heartbeat", 1000);
    guide::submit(graph, "search complete", 5000);
    guide::require(graph.runtime->run().stop_reason == adelia::RunStopReason::FuturePending, "expected future work");
    std::cout << "t=0: job submitted\n";
    guide::checked(graph.runtime->advance_time_to(1000));
    guide::require(graph.runtime->run().committed == 1U && guide::state(graph) == "heartbeat", "heartbeat blocked");
    std::cout << "t=1000: heartbeat processed\n";
    guide::checked(graph.runtime->advance_time_to(4999));
    guide::require(graph.runtime->run().processed == 0U, "completion delivered early");
    std::cout << "t=4999: search still pending\n";
    guide::checked(graph.runtime->advance_time_to(5000));
    guide::require(graph.runtime->run().committed == 1U && guide::state(graph) == "search complete", "completion missing");
    std::cout << "t=5000: search result accepted\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

В t=4999 проверяется `processed == 0`, в t=5000 — ровно один commit. Отсутствие готовой работы не равно завершению внешней задачи. Для повторения используй CTest selector главы 1 с `logical_time`.
