# 7. Наблюдение, история и хранение

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Предыдущая глава](06-host-and-providers.md) · [К оглавлению](README.md) · [English](../en/07-replay-and-storage.md) · [Следующая глава](08-agents-and-authority.md)

## 7.1. Посмотреть состояние, не изменяя его

[snapshot_replay.cpp](../../../examples/developer_guide/snapshot_replay.cpp)
использует `inspect_node` и постраничный `read_journal(from_sequence, limit)`.
Курсор включительный: запись с указанным номером входит в страницу;
следующая страница начинается с `next_sequence`. Значение `limit` — от 1 до
4096, ограничение в байтах относится ко всей странице. Результаты возвращаются
как самостоятельные копии. Между запросами приложение может добавить записи,
поэтому несколько страниц не обязательно относятся к одному снимку.
Автоматического удаления старых записей сейчас нет.

Журнал содержит типы событий (`signal_accepted`, `signal_delivered`, `transition_completed/rejected`, `state_committed`, `outgoing_signal_created`), идентификаторы, время, порядок и причинные связи. Его текстовое семантическое представление не содержит всех байтов состояния, входов и выходов. Снимок хранит необходимые дополнительные данные, включая ожидающие сигналы.

Полный `inspect()` остаётся диагностической копией всей системы. Узкая
проекция не копирует весь журнал под капотом. Это операторский доступ только
между переходами, не доступ behavior к чужому состоянию.

## 7.2. Snapshot и replay

В том же примере playback не меняет счётчик вызовов поведения и текущее
состояние; семантический журнал совпадает с проекцией после restore. Затем
программа уничтожает старый runtime, восстанавливает контрольную точку в новом
совместимом экземпляре и продолжает обработку единственного отложенного входа
при t=5000.

```text
playback callbacks=0; semantic traces equal; future queue resumed
```

`playback` проверяет снимок и возвращает его проекцию, не вызывая поведение узлов и не меняя работающий runtime. `deterministic_reexecution` подготавливает допустимое состояние для дальнейшего исполнения; сам этот вызов обработчики не запускает. `restore` проверяет fingerprint графа, идентичность runtime, схемы и ограничения состояния, журнал и счётчики последовательности. После восстановления автоматическое исполнение остаётся на паузе. Для продолжения создай совместимый runtime с зарегистрированными объектами поведения и независимым `ManualClock`, затем вызови `restore`, `resume` и `run`. Восстановление не должно повторно использовать идентичности событий уже продолжающейся истории.

История не превращает произвольный внешний вызов в детерминированный. Чтобы воспроизвести provider observation, нужно сохранить сам необходимый вход и его provenance, а не только текст «HTTP succeeded».

## 7.3. Durable: отдельный владелец публикации

D1 хранит проверяемые записи добавления. У потока есть текущая вершина (head),
следующий номер последовательности и контрольная сумма предшественника.
Пакетная запись проверяет ожидаемые вершины и публикует связанный набор записей.
`LocalFileDurableStore` требует `recover` перед чтением или добавлением.
Контрольная сумма проверяет байты; смысл записей проверяет владелец формата.

Runtime, координатор и хранилище имеют разные состояния, которые нужно
сохранять согласованно. Копии памяти C++-объектов для этого недостаточно.
Ограниченный профиль фиксированного плана использует версионируемые кодеки
владельцев, штатное восстановление runtime, воспроизведение workflow и точную
привязку идентификаторов. Публикация `Completed` должна опираться на данные,
подтверждённо записанные в хранилище.

## 7.4. Восстановимый workflow в узком профиле

Полная программа
[durable_workflow.cpp](../../../examples/developer_guide/durable_workflow.cpp)
использует `adelia::integration::BoundedWorkflowSession`. Этот объект владеет
runtime, координатором и локальным адаптером D1. Приложение задаёт неизменные
граф и план, начальные состояния, ограничения и фабрику новых объектов поведения.
Доступа к изменению внутренних объектов сессии нет; наблюдения возвращаются
как отдельные копии.

```text
load: Begin → continue → durable Completed
check: Begin → закрыть session
        → открыть и проверить данные → явно continue → durable Completed
aggregate: Begin → continue → durable Completed
```

`begin_work` сохраняет точный typed ingress и attempt без вызова behavior.
`continue_work` вычисляет результат во внутреннем runtime. Его `candidate_run`
описывает предварительное вычисление. Только результат координатора `Committed`
подтверждает принятие согласованной пары контрольных точек runtime/workflow.
Локальной фиксации кандидата для этого недостаточно. Отказ, отложенный вход и
исчерпание числа шагов сохраняют принятый срез `InFlight`. Пример отдельно
проверяет отказ и неизменность принятого состояния.

После закрытия программа читает зафиксированную запись через D1. При повторном
открытии сессия проверяет смысл всех необходимых записей по правилам их владельцев.
Завершённая `load` не вызывается снова. Восстановленная `check` не исполняется
сама: приложение получает копию `current_attempt` из `inspect_work` и явно
продолжает работу с новым наблюдением plan/frontier. Это восстановление после
перезапуска процесса и успешного локального сброса данных (flush). Учебный пример
моделирует перезапуск уничтожением и повторным созданием всех владельцев.

Счётчиков D1 недостаточно для проверки совместной публикации. Восстановление
проверяет отдельную транзакцию начального anchor и точную пару runtime/workflow
в каждой следующей транзакции, включая её identity и позиции записей.
Между срезами байты состояния, схема и ревизия узла без нового `state_committed`
должны оставаться прежними. Эта проверка не исполняет функции и не доказывает
подлинность произвольно заменённого файла или корректность вычисления C++.

```text
verified committed record; restart callbacks=0; exact InFlight continued
rejected candidate kept InFlight; external effects=0
```

Профиль допускает только детерминированные вычисления без внешних эффектов,
фиксированный план и одну попытку `InFlight`. Совместимость поведения и кодеков
приложение заявляет через `behavior_profile`; библиотека не доказывает чистоту C++.
Неопубликованная чистая попытка при явном продолжении может вычисляться повторно.
Гарантии exactly-once для callback-функций и общего workflow Resume нет.
Полные контрольные точки ограничены по размеру, но с ростом истории суммарный
объём журнала растёт квадратично. Уплотнение журнала и удаление старых записей
здесь не предусмотрены.

Если исход добавления записей неизвестен, нельзя продолжать или повторять работу
вслепую: нужно уничтожить сессию, открыть журнал снова и проверить фактический срез.
Если вызов бросил исключение, проверь `recovery_required()` перед любым
продолжением; журнал после ошибки инициализации тоже нельзя слепо удалять.
Пример обрабатывает неизвестный исход как остановку с сохранением журнала;
принудительная потеря acknowledgement проверяется отдельными регрессиями
библиотеки, не имитируется успешной учебной трассой.
Повреждённый хвост с неоднозначным исходом сохраняется для явного исправления
приложением. Поддерживаемая конфигурация требует единого слинкованного реестра
реализаций и одного владельца пространства имён журнала. Гарантий сохранности
при потере питания, записи из нескольких процессов, распределённого консенсуса
и exactly-once для внешних эффектов нет. Подтверждение сохранения не доказывает
физическое действие и само по себе не разрешает произвольный Resume.

## 7.5. Проверить playback и продолжить очередь

Два последовательных фрагмента из `main` [snapshot_replay.cpp](../../../examples/developer_guide/snapshot_replay.cpp).
Перед ними создан `original = guide::make_text_runtime("snapshot", false, &calls)`,
принят `hello`, принят будущий `future` на t=5000 и выполнен первый переход;
`calls` — счётчик callback. `using namespace adelia;` действует в `main`.

```cpp
const auto checkpoint = guide::checked(original.runtime->snapshot());
const auto before = guide::checked(original.runtime->inspect());
const auto played = guide::checked(original.runtime->replay(checkpoint, ReplayMode::playback));
guide::require(calls == 1U, "playback invoked callback");
guide::require(semantic_journal(before.journal_records) == semantic_journal(played.frame.journal_records),
               "playback semantic trace differs");
guide::require(guide::state(original) == "hello", "playback mutated live state");
```

Между фрагментами программа проверяет постраничное чтение журнала. Затем
освобождает прежнего владельца продолжаемой истории и создаёт совместимый runtime
с **отдельным ManualClock**, тем же графом, identity и поведением:

```cpp
original.runtime.reset(); // Transfer continuing ownership; never run both histories.
auto restored = guide::make_text_runtime("snapshot", false, &calls);
guide::checked(restored.runtime->restore(checkpoint));
guide::require(restored.runtime->run().stop_reason == RunStopReason::Paused, "restore must remain paused");
const auto restored_frame = guide::checked(restored.runtime->inspect());
guide::require(semantic_journal(restored_frame.journal_records) == semantic_journal(played.frame.journal_records),
               "restored trace differs from playback");
guide::require(restored_frame.pending_signals.size() == 1U, "future queue lost on restore");
guide::checked(restored.runtime->resume());
guide::checked(restored.runtime->advance_time_to(4999));
guide::require(restored.runtime->run().processed == 0U, "restored future delivered early");
guide::checked(restored.runtime->advance_time_to(5000));
guide::require(restored.runtime->run().committed == 1U && guide::state(restored) == "future", "restore did not continue");
guide::require(calls == 2U, "completed callback repeated during restore");
```

Playback не вызывает поведение. Restore принимает состояние, но оставляет run
на паузе; только явный `resume` допускает продолжение. Snapshot не является
готовым переносимым файлом: для байтового формата предназначены
`encode_runtime_checkpoint` / `decode_runtime_checkpoint`. Долговременное
сохранение и подтверждение публикации — отдельный профиль разделов 7.3–7.4.
