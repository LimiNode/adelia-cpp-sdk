# ADELIA C++ SDK: индекс документации

[English](INDEX.md) · [Quickstart](QUICKSTART-RU.md)

Начните с введения [RU](INTRODUCTION-RU.md) / [EN](INTRODUCTION.md), если хотите понять концепции и границы библиотеки, или с Quickstart [RU](QUICKSTART-RU.md) / [EN](QUICKSTART.md), если хотите сразу собрать первый граф.

## Маршруты разработчика

| Задача | С чего начать | Затем |
| --- | --- | --- |
| Собрать первый граф | Quickstart [RU](QUICKSTART-RU.md) / [EN](QUICKSTART.md) | [hello_world](../examples/developer_guide/hello_world.cpp) |
| Использовать typed API | [Руководство по typed API (EN)](guides/typed-graph-api.md) | [starter_components](../examples/developer_guide/starter_components.cpp) |
| Изучить библиотеку последовательно | Руководство [RU](guides/ru/README.md) / [EN](guides/en/README.md) | [Каталог примеров (EN)](../examples/developer_guide/README.md) |
| Собрать агентное приложение | [Coding-agent пример](../examples/developer_guide/coding_agent.cpp) | [ProviderAttempt (EN)](PROVIDER_ATTEMPT.md) |
| Восстановить ограниченный workflow | [Контракт сессии (EN)](BOUNDED_WORKFLOW_SESSION.md) | [durable_workflow](../examples/developer_guide/durable_workflow.cpp) |
| Исследовать историю и состояние | [Observability (EN)](OBSERVABILITY.md) | [observability пример](../examples/developer_guide/observability.cpp) |
| Собрать вспомогательные компоненты | [Starter components (EN)](STARTER_COMPONENTS.md) | `<adelia/starter_nodes.hpp>` |
| Проверить текущие границы | [Ограничения beta.1 (EN)](BETA1_DX_LIMITATIONS.md) | [Состояние реализации (EN)](IMPLEMENTATION_STATUS.md) |

## Экспортируемые цели

| CMake target | Заголовки | Назначение |
| --- | --- | --- |
| `adelia::core` | `<adelia/core.hpp>`, `<adelia/GraphBuilder.hpp>` | Описание графов, типы, сигналы и валидация |
| `adelia::graph_config` | `<adelia/graph_config.hpp>` | Кодек декларативной конфигурации графа |
| `adelia::runtime` | `<adelia/runtime.hpp>` | Детерминированное локальное исполнение, состояние и replay |
| `adelia::embedded_host` | `<adelia/embedded_host.hpp>` | Жизненный цикл, входные события и управляемые переходы |
| `adelia::standard_nodes` | `<adelia/standard_nodes.hpp>`, `<adelia/typed_nodes.hpp>`, `<adelia/starter_nodes.hpp>` | Типизированные адаптеры, кодеки и вспомогательные компоненты |
| `adelia::workflow` | `<adelia/workflow.hpp>` | Описания workflow, ревизии планов и ограниченная координация |
| `adelia::durable` | `<adelia/durable.hpp>` | Контракты хранения и ограниченное локальное сохранение |
| `adelia::integration` | `<adelia/integration.hpp>` | ProviderAttempt и ограниченная durable-сессия |
| `adelia::authority` | `<adelia/authority.hpp>` | Контракты полномочий и свидетельств |
| `adelia::agent` | `<adelia/agent.hpp>` | Агентные контракты и интерфейс хранилища памяти |
| `adelia::observability` | `<adelia/observability.hpp>` | DOT/JSON-проекции для чтения |

Подключайте цели, которым принадлежат используемые заголовки. Подключение цели не запускает планировщик; внешним вводом-выводом управляет приложение. Установленные заголовки и цели CMake образуют публичный интерфейс.

## Типизированный API

`<adelia/GraphBuilder.hpp>` (цель `adelia::core`) предоставляет именованные внешние и обязательные входы. `<adelia/core.hpp>` содержит агрегат и фабрику `SignalDraft::for_ingress`.

`<adelia/typed_nodes.hpp>` (`adelia::standard_nodes`) предоставляет регистрацию обычных функций, явное создание поведения и кодеки. `<adelia/runtime.hpp>` предоставляет общую регистрацию, seal, submit и run.

[Руководство по типизированному API (EN)](guides/typed-graph-api.md) описывает три уровня регистрации, независимые бюджеты состояния, время и измеренную стоимость настройки. [starter_components](../examples/developer_guide/starter_components.cpp) содержит исполняемый пример явной привязки.

Подробные контракты доступны на английском там, где отдельного русского перевода ещё нет.
