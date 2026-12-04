# ADELIA C++17 SDK: быстрый старт

[English](QUICKSTART.md) · [Индекс SDK](INDEX-RU.md)

Краткий путь к первому детерминированному графу. Полный исходник — [hello_world.cpp](../examples/developer_guide/hello_world.cpp).

## Сборка и запуск

```sh
cmake -S . -B .build/quickstart -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DADELIA_BUILD_EXAMPLES=ON -DADELIA_BUILD_TESTS=ON
cmake --build .build/quickstart --parallel
ctest --test-dir .build/quickstart --no-tests=error -R "^adelia[.](guide|sdk[.]example)[.]hello_world$" -V
```

Для Visual Studio уберите `-G Ninja` и `CMAKE_BUILD_TYPE`, добавьте `--config Release` к build/install и `-C Release` к CTest.

Пример `adelia_hello_world` выводит `Hello, ADELIA!`. Он создаёт граф, регистрирует типизированный transform и приёмник, передаёт один сигнал и запускает детерминированный runtime. Функция вызывается синхронно; для воспроизводимости она должна быть детерминированной и не выполнять внешних действий.

## Регистрация обычной функции

Следующий вызов — фрагмент полного [Hello World](../examples/developer_guide/hello_world.cpp), в котором определены `runtime`, `graph`, `hello_node`, `hello_in`, `hello_result_out`, `greet`, `checked` и `guide::text`. Это не самостоятельная программа.

```cpp
checked(register_typed_transform<std::string, std::string>(
    runtime, graph, hello_in, hello_result_out, greet, guide::text("")));
```

Начальное состояние задаётся явно. Далее можно указать `ResourceBounds` и вместимость mailbox — очереди входных сообщений узла. Функция проверяет совпадение fingerprint графа и runtime, принадлежность дескрипторов портов (handles), их направления и принадлежность одному узлу, затем использует существующий адаптер и `register_node`. Она не вызывает `seal()` или `run()` и не разрешает публикацию на неподключённый выход. Созданное поведение передаётся во владение runtime; ссылка на builder не сохраняется.

Каждый вызов заново строит и проверяет граф. Для ручной привязки и массовой регистрации есть [явный путь](guides/typed-graph-api.md#explicit-construction-remains-available). Полный Hello World показывает настройку runtime, состояние и обработку ошибок вместе.

Выберите уровень регистрации:

1. `register_typed_transform()` — регистрация обычной функции с привязками графа.
2. `make_typed_transform()` — создание поведения для явной привязки и регистрации.
3. `register_node()` — регистрация произвольного поведения с явной политикой выхода.

[Пример starter_components](../examples/developer_guide/starter_components.cpp) демонстрирует второй вариант. Ни один из этих вызовов не выполняет seal/run.

## Входы и приём сообщений

Для внешнего ввода используйте `graph.add_external_input(node, "in", schema)`. Для обязательного внутреннего входа — `graph.add_required_input(node, "in", schema)`. Эти функции делегируют `add_input` с флагами `(true, false)` и `(false, true)` соответственно. Обычный необязательный внутренний вход остаётся доступен; валидация и каноническая идентичность графа не меняются.

После регистрации всех поведений и `seal()` полный пример передаёт сообщение:

```cpp
checked(runtime.submit(SignalDraft::for_ingress(
    hello_node.id(), hello_in.id(), guide::text("ADELIA"))));
```

`for_ingress` только создаёт агрегат. `submit` проверяет назначение, разрешение внешнего ввода, схему и ёмкость mailbox и присваивает идентификатор события. Origin, source port, cause и trace не заданы. Отсутствующее время доставки означает текущее логическое время runtime; явный четвёртый аргумент `0` остаётся нулём. Будущее логическое время откладывает доставку. Приём не выполняет переход: отдельно вызовите `run()` и проверьте отчёт.

## Установка и подключение

```sh
cmake --install .build/quickstart --prefix .build/quickstart/install
```

Следующий фрагмент CMake предназначен для внешнего проекта:

```cmake
find_package(adelia 0.1 CONFIG REQUIRED)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE
  adelia::standard_nodes
  adelia::integration
  adelia::observability)
```

`adelia::integration` содержит `ProviderAttempt`: он сохраняет принятый результат и позволяет повторить доставку после известного локального отказа без повторного вызова внешнего провайдера. `adelia::observability` предоставляет ограниченные детерминированные DOT/JSON-проекции. Оба API необязательны; приложению поручены внешний ввод-вывод и управление жизненным циклом.

Полные CMakeLists.txt для `find_package` и `add_subdirectory` приведены во [введении](INTRODUCTION-RU.md). См. также [ограничения](BETA1_DX_LIMITATIONS.md), [состояние реализации](IMPLEMENTATION_STATUS.md) и [руководство по типизированному API](guides/typed-graph-api.md).
