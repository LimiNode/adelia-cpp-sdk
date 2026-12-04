# 1. Зачем нужна ADELIA

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[К оглавлению](README.md) · [English](../en/01-introduction.md) · [Следующая глава](02-first-graph.md)

## 1.1. Собственные приложения и агентные циклы

Представь помощника, который разбирает ошибку в программе: читает исходники,
запрашивает модель, запускает тесты, проверяет предложенное изменение и решает,
что делать дальше. Можно взять готовую агентную обвязку. Если нужны собственные
состояния, правила взаимодействия компонентов и проверяемые этапы исполнения,
ADELIA позволяет собрать такой цикл в приложении на C++17. Модели, инструменты
и память подключает приложение; узлы получают выбранные наблюдения.

Графовые вычисления давно применяются в вычислительных библиотеках и агентных
фреймворках. ADELIA предоставляет встраиваемую среду с локальным состоянием
компонентов, типизированными границами сообщений, управляемым временем и историей
переходов. На этой основе можно строить прикладные системы и сравнивать способы
организации агентных вычислений. Подробное позиционирование и исследовательские
направления приведены в README поставки SDK: [RU](../../../README-RU.md),
[EN](../../../README.md). В исходном репозитории публичные тексты хранятся в
`tools/public-sdk/README-CODING-AGENT-RU.md` и `README-CODING-AGENT.md`.

Метеостанция поможет изучить эти механизмы на небольшой задаче. Датчик выдаёт
измерение, обработчик проверяет значение, экран сохраняет результат, пороговый
компонент учитывает превышение. Позже те же границы пригодятся для сообщений
модели, результатов инструментов и состояния многоэтапной задачи.

```mermaid
flowchart TB
  S[Датчик: измерение] --> F[Проверка значения]
  F --> D[Экран]
  F --> A[Порог: предупреждение]
```

**Узел** хранит локальное состояние и выполняет поведение. **Порты** объявляют
входы и выходы, **связи** задают маршруты. **Граф** описывает компоненты и связи;
**runtime** принимает сообщения и проверяет предложения переходов. При штатном
отклонении состояние и исходящие сообщения предложения не фиксируются. Вход
уже доставлен, отказ записан в историю; произвольные C++-эффекты не откатываются.

## 1.2. Что входит в beta.1

| Область | Реализованная возможность |
| --- | --- |
| Core / Runtime | Идентификаторы, схемы, проверка графа, локальные переходы, логическое время, snapshots, journal/replay |
| Graph config / Embedded host | JSON-конфигурация и привязка разрешённых реализаций, управление жизненным циклом |
| Standard nodes | Адаптер функций и операции с payload |
| Workflow | Типизированные определения, планы, ограниченный локальный координатор, проекция Join J0 |
| Durable | Backend-neutral append protocol, локальный append-only файл в ограниченном профиле |
| Authority | Локальные решения о полномочиях/leases, симуляция partition |
| Agent | Фасад подграфа, интерфейс памяти и детерминированный fake |

Типизированные кодеки, публикация через выходные порты, `GraphBuilder`, отчёты
исполнения и ограниченные наблюдения координатора помогают строить такие
приложения. Полная интеграция моделей и памяти, исполнение Onto4, саморазвитие,
контроль внешних физических эффектов и распределённый планировщик остаются
отдельными направлениями разработки.

## 1.3. Подключение

Нужны компилятор C++17 и CMake 3.20+. Точный набор испытанных версий указан в ведомости кандидата; заявленная минимальная версия сама по себе не означает проверку каждой платформы. Ninja удобен, но не обязателен. Для первого запуска из SDK checkout:

```sh
cmake -S . -B .build/guide -DCMAKE_BUILD_TYPE=Release -DADELIA_BUILD_EXAMPLES=ON -DADELIA_BUILD_TESTS=ON
cmake --build .build/guide --parallel
ctest --test-dir .build/guide --output-on-failure
cmake --install .build/guide --prefix .build/guide/install
```

Для multi-config генератора (Visual Studio) выбрать `--config Release` для build/install и `-C Release` для CTest.
Для самого короткого запуска выбери [hello_world.cpp](../../../examples/developer_guide/hello_world.cpp): одна функция приветствия, одно преобразование и один приёмник. Цель `adelia_hello_world` печатает `Hello, ADELIA!`; запуск — `ctest --test-dir .build/guide --no-tests=error -R "^adelia[.](guide|sdk[.]example)[.]hello_world$" -V`.
Селектор подходит для checkout (`adelia.guide.hello_world`) и извлечённого SDK (`adelia.sdk.example.hello_world`) и выдаёт ошибку, если тест отсутствует.

Target `adelia_hello_graph` печатает две строки: `display: HELLO ADELIA; committed=4`
и `alarm: HELLO ADELIA; committed=4`. Запустить его можно через
`ctest --test-dir .build/guide --no-tests=error -R "^adelia[.](guide|sdk[.]example)[.]hello_graph$" -V`.
В Windows одноконфигурационный бинарник расположен в
`.build/guide/adelia_hello_graph.exe`, в Linux — без `.exe`; Visual Studio
добавляет подкаталог `Release`.

Для отдельного приложения скопируй
[hello_graph.cpp](../../../examples/developer_guide/hello_graph.cpp) как `main.cpp`,
а [graph_support.hpp](../../../examples/developer_guide/graph_support.hpp) — рядом.
Это исходники примера, не установленные заголовки библиотеки. `CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_app LANGUAGES CXX)
find_package(adelia 0.1 CONFIG REQUIRED)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE adelia::standard_nodes)
```

```sh
cmake -S . -B .build/app -DCMAKE_PREFIX_PATH=/absolute/path/to/adelia/.build/guide/install
cmake --build .build/app
```

Замени абсолютный prefix на каталог своей установки. Для `add_subdirectory` и запуска на Windows/Linux смотри [каталог примеров](../../../examples/developer_guide/README.md). Не смешивай заголовки и библиотеки разных ревизий. Общий `<adelia.hpp>` включает все домены; первый пример использует `<adelia/GraphBuilder.hpp>` и `<adelia/typed_nodes.hpp>` через общий `graph_support.hpp`. Один `<adelia/runtime.hpp>` не объявляет эти вспомогательные API.

## 1.4. Что переносить в граф

В приложении с потоком котировок сетевой ввод, декодирование протокола и расчёт
индикатора на каждом тике могут оставаться в специализированном C++-коде.
После агрегирования приложение передаёт в ADELIA свечу, сигнал, изменение
позиции или результат внешней операции. Узлы проверяют событие, обновляют
локальное состояние и предлагают следующий запрос; приложение проверяет допуск
и выполняет внешнюю операцию.

```mermaid
flowchart TB
  N[Сеть и декодирование] --> T[Обработка тиков и индикаторы]
  T --> E[Выбранное событие]
  E --> G[Вход графа: сигнал и состояние]
  G --> H[Приложение: допуск и внешняя операция]
  H --> E
```

Это возможная граница компонентов, а не готовая торговая система. Отдельные
тики тоже можно передавать в граф. Выбор зависит от нагрузки, требований к
задержке и воспроизводимости и результатов измерений на своём workload;
пригодность для HFT здесь не установлена. Примеры
[embedded host](../../../examples/embedded_graph_host/main.cpp) и
[MGC integration](../../../examples/mgc_integration_demo/main.cpp) показывают
разделение приложения, потока данных и графового исполнения.
