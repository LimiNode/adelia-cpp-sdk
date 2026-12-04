# 6. Внешний мир: EmbeddedGraphHost, HTTP и память

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Предыдущая глава](05-workflows.md) · [К оглавлению](README.md) · [English](../en/06-host-and-providers.md) · [Следующая глава](07-replay-and-storage.md)

## 6.1. Host владеет внешними ресурсами

Узел не должен открывать сокет или обращаться к внешней базе в `transition()` за незаписанным результатом. При повторном исполнении вызов мог бы вернуть другое значение или совершить действие второй раз. Поэтому приложение (host) принимает события, выполняет ввод-вывод через свои адаптеры, записывает наблюдения и передаёт в runtime типизированные входы. Узлы вычисляют следующее состояние по предоставленным данным.

`graph_config::decode`, `validate` и `encode` работают с документом конфигурации графа. `NodeImplementationRegistry` задаёт разрешённые токены реализаций, а `HostFactory::create_behavior` создаёт объект поведения по такому токену. JSON описывает топологию и настройки; исполняемый C++-код предоставляет приложение.

У `EmbeddedGraphHost` есть жизненный цикл `prepare → start → deliver/drain → stop → shutdown`. `start` возвращает generation; внешний sample должен соответствовать активному binding и generation. После остановки нельзя принимать старые samples как актуальные. См. `examples/embedded_graph_host`, `examples/embedded_graph_consumer`, `examples/mgc_integration_demo`.

Существуют два профиля: `managed_transition` принимает внешний вход в runtime
и пытается обработать готовые события; `host_managed_stream` кладёт sample в
ограниченную очередь компонента host. В поддерживаемом потоковом профиле
переполнение удаляет старейший sample. `deliver_report` возвращает
`DeliveryReport`: admission, event identity, необязательный RunReport,
dropped_oldest и failure. `deliver` остаётся совместимым адаптером; его success
не подтверждает успешный transition. Будущий sample может остаться в очереди,
а общий drain — обработать ранее ожидавшие события. Поля и ограничения описаны
в публичном `<adelia/embedded_host.hpp>`.

Принятую отложенную работу продолжают без нового sample:
`advance_time_to(1000)` продвигает собственный ManualClock, затем
`run_pending(max_steps)` обрабатывает готовые сообщения runtime.
`drain()` относится только к компонентам host. С SystemClock или своим IClock
время задаётся самими часами, а host вызывает `run_pending`.
Методы требуют активного managed host и последовательного доступа;
вызовы из callback отклоняются. StepLimit в rich report сохраняет очередь
для явного продолжения. Прежний `deliver` вместо этого возвращает
`budget_exceeded` и останавливает host. Обычный transition rejection host
не останавливает; operational failure сохраняет наблюдённый прогресс и
освобождает ресурсы.

## 6.2. Псевдо HTTP-запрос за 150 мс

Учебная модель (без curl, sockets, сети):

```text
[t=0]   request req-1 to /weather
[t=150] completion req-1: 200, temperature=23.5
[t=150] runtime accepts observation and updates view
```

Запрос — типизированный DTO приложения с идентификатором, областью действия, сроком и поколением. Имитация провайдера возвращает записанный ответ или тайм-аут с временем готовности. Перед доставкой приложение проверяет поколение и идентификатор запроса, затем отправляет `SignalDraft` через внешний вход. Узел получает ответ как данные и решает, что делать дальше. Ошибка HTTP тоже может быть данными, без отказа всего runtime.

Рабочий пример — [fake_http.cpp](../../../examples/developer_guide/fake_http.cpp).
Его небольшой host-owned helper находится в
[provider_support.hpp](../../../examples/developer_guide/provider_support.hpp).
Это вспомогательный код приложения; публичный API `ProviderAttempt` описан в
[отдельном контракте](../../PROVIDER_ATTEMPT.md).

Второй сценарий: request deadline=1000, fake completion due=5000. В t=1000 host публикует timeout, в t=5000 не принимает старый response как успешное продолжение. Timeout не доказывает, что реальный сервер не совершил действие. Не выполнять автоматические retry внешних эффектов.

## 6.3. Поиск в памяти без Agent Memory CPP

Есть `IMemoryBackend`, `FakeMemoryBackend`, `MemoryWriteRequest`, `MemoryRecallRequest`, `MemoryRecallResult`. Адаптер не является сервисом, доступным напрямую из transition. Он вызывается host. Fake хранит записи в RAM, различает matches/no_matches/backend_unavailable.

[memory_recall.cpp](../../../examples/developer_guide/memory_recall.cpp)
вызывает FakeMemoryBackend на стороне host, добавляет виртуальную задержку,
проверяет совпадение request/result binding и подаёт recorded ingress. Отдельно
проверяются пустой результат и недоступность backend.

Ожидаемый вывод:

```text
t=100 matches: temperature: 22 C
t=200 no_matches
t=300 backend_unavailable
recorded ingress replayed; backend searches=3
```

Fake использует поиск подстроки в байтах, scope и limit. Это не семантический
поиск. Пустой список provenance допустим для fake; непустые ссылки проверяются
на структурную валидность. Настоящий адаптер возвращает provenance согласно
своему контракту. Host вызывает backend вне transition и моделирует результаты
при t=100/200/300. Воспроизведение использует записанные входы и не делает новый
recall. Неверный scope и binding проверяются отдельно от наличия совпадений.

## 6.4. Переиндексация: долгоживущая работа

Большая индексация может длиться гораздо дольше поиска. В примере ей отведено 5000 мс. Приложение получает задачу `reindex`, координатор отмечает попытку как `InFlight`. Пока она активна, моделируются запрос к текущему индексу при t=200 и heartbeat при t=1000. При t=5000 приходит результат переиндексации. Приложение сверяет запуск, план, границу и попытку, затем принимает допустимый результат и подтверждает работу. Атомарная замена индекса и согласованность реальной базы требуют отдельного контракта хранилища.

```text
0 ms     reindex started (attempt R1)
200 ms   recall result from existing index
1000 ms  heartbeat
5000 ms  reindex completion R1 accepted
```

При отмене или замене плана старый результат R1 должен быть отвергнут. Пример показывает координацию в одном потоке. Реальную длительную работу можно вынести в рабочий поток приложения, но все изменения ADELIA по-прежнему нужно сериализовать. Имитация не ждёт в реальном времени и не требует модели или базы данных. Интеграция Agent Memory CPP остаётся будущей работой через отдельный адаптер; поведение всех узлов для этого менять не потребуется.

Программа [memory_maintenance.cpp](../../../examples/developer_guide/memory_maintenance.cpp)
связывает host-owned reindex completion с точной попыткой координатора,
обрабатывает запрос и heartbeat в это время и проверяет отказ от позднего
результата отменённой попытки. Ни один пример не требует Agent Memory CPP,
реальной базы, сокета или сна внутри transition. Ожидаемые результаты и команды —
в [каталоге примеров](../../../examples/developer_guide/README.md).

## 6.5. Два интерфейса на стороне приложения

Фрагмент из `main` [memory_recall.cpp](../../../examples/developer_guide/memory_recall.cpp),
после `using namespace adelia; using namespace guide;`:

```cpp
FakeMemoryBackend memory;
const auto written = checked(memory.write({"demo", text("temperature: 22 C"), {}}));
require(written.stored, "fake memory write failed");
```

`write` возвращает `MemoryWriteResult`, а `recall` — `MemoryRecallResult` с
отдельным статусом. `no_matches` — успешный поиск без совпадений;
`backend_unavailable` — другое наблюдение, не пустой успешный поиск.

Публичный `ProviderAttempt` отслеживает один внешний запрос. `create` проверяет
идентичность запроса, ограничения, срок и поколение; обработчик доставки
необязателен. Метод не запускает работу провайдера. После приёма ответа `accept`
сам синхронно вызывает заданный обработчик и отдельно сообщает результат доставки.

Сохрани программу рядом с
[graph_support.hpp](../../../examples/developer_guide/graph_support.hpp).
Host передаёт записанный ответ; обработчик имитирует заполненную локальную
очередь при первом вызове и подтверждает доставку при втором. Захваченные
локальные объекты живут до уничтожения попытки.

```cpp
#include "graph_support.hpp"
#include <adelia/integration/ProviderAttempt.hpp>

#include <iostream>

int main() try {
    using namespace adelia;
    using namespace adelia::integration;
    using guide::checked;
    using guide::require;
    int calls = 0;
    std::string delivered;
    auto attempt = checked(ProviderAttempt::create(
        {"read-1", "read", "weather", 100, 1},
        [&](const ProviderAttemptCompletion& completion) {
            if (++calls == 1) return Result<void>::failure(
                {FailureCode::transition_rejected, "local queue full", true});
            delivered = completion.payload;
            return Result<void>::success();
        }));
    const ProviderAttemptCompletion completion{
        "read-1", 1, 10, ProviderAttemptOutcome::success, "23.5 C"};
    const auto admission = checked(attempt.accept(completion, 10));
    require(admission.admitted(), "provider response not admitted");
    require(admission.delivery == ProviderAttemptDeliveryState::rejected,
            "expected a known local delivery refusal");
    require(calls == 1 && delivered.empty() && admission.delivery_failure,
            "accept must invoke the hook and report its refusal");
    const auto delivery = checked(attempt.deliver());
    require(delivery == ProviderAttemptDeliveryState::delivered,
            "local delivery retry failed");
    require(calls == 2 && delivered == completion.payload,
            "retained response not delivered");
    const auto duplicate = checked(attempt.accept(completion, 10));
    require(!duplicate.admitted() && calls == 2,
            "duplicate response caused another delivery");
    std::cout << "provider admitted; local delivery retried; hook calls=2\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

Ожидаемый вывод:

```text
provider admitted; local delivery retried; hook calls=2
```

`checked(accept(...))` проверяет внешний `Result`. Затем `admitted()` проверяет
приём ответа провайдера, а `delivery` сообщает результат отдельного локального
шага. Известный отказ обработчика сохраняет ответ; `deliver()` повторяет
только доставку, без новой отправки запроса провайдеру. Обработчик вправе вернуть
обычный отказ лишь тогда, когда точно не доставил ответ.

| Действие | Поведение |
| --- | --- |
| `create(request, hook, limits)` | Проверяет запрос и ограничения; `hook` можно не задавать |
| `accept(completion, now)` | Проверяет привязку, поколение, время и ограничения; сохраняет принятый ответ и вызывает заданный обработчик |
| `deliver()` | Продолжает доставку сохранённого ответа после известного отказа, без повторного запроса провайдеру |
| `cancel(now)` / `expire(now)` | Закрывает локальный приём; не доказывает остановку внешней работы |

Без обработчика принятый ответ сохраняется, а доставка получает статус
`delivered`; вызова callback и входа в runtime при этом нет. Исключение из
обработчика делает доставку `uncertain` и запрещает его повторный вызов.
Приложение должно выяснить, произошла ли доставка. Ни один из этих исходов
не доказывает внешний эффект и не гарантирует его однократное исполнение.
Подробности — в [контракте ProviderAttempt](../../PROVIDER_ATTEMPT.md) и
примере [coding_agent.cpp](../../../examples/developer_guide/coding_agent.cpp).
