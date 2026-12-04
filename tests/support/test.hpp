#pragma once

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace adelia::test {

using TestFunction = void (*)();

struct TestCase {
    std::string name;
    TestFunction function;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> value;
    return value;
}

struct Registrar {
    Registrar(std::string name, TestFunction function) {
        registry().push_back({std::move(name), function});
    }
};

inline void require(bool condition, const char* expression, const char* file,
                    int line) {
    if (!condition) {
        throw std::runtime_error(
            std::string{file} + ":" + std::to_string(line) +
            " requirement failed: " + expression);
    }
}

inline int run_all() {
    if (registry().empty()) {
        std::cerr << "[FAIL] no tests registered\n";
        return 1;
    }

    std::size_t failures = 0;
    for (const auto& test : registry()) {
        try {
            test.function();
            std::cout << "[PASS] " << test.name << '\n';
        } catch (const std::exception& exception) {
            ++failures;
            std::cerr << "[FAIL] " << test.name << ": "
                      << exception.what() << '\n';
        } catch (...) {
            ++failures;
            std::cerr << "[FAIL] " << test.name << ": unknown exception\n";
        }
    }
    std::cout << registry().size() - failures << "/" << registry().size()
              << " tests passed\n";
    return failures == 0 ? 0 : 1;
}

}  // namespace adelia::test

#define ADELIA_TEST_CONCAT_INNER(a, b) a##b
#define ADELIA_TEST_CONCAT(a, b) ADELIA_TEST_CONCAT_INNER(a, b)
#define TEST_CASE(name)                                                        \
    static void ADELIA_TEST_CONCAT(test_function_, __LINE__)();                \
    static ::adelia::test::Registrar                                           \
        ADELIA_TEST_CONCAT(test_registrar_, __LINE__){                          \
            name, ADELIA_TEST_CONCAT(test_function_, __LINE__)};               \
    static void ADELIA_TEST_CONCAT(test_function_, __LINE__)()
#define REQUIRE(expression)                                                     \
    ::adelia::test::require(static_cast<bool>(expression), #expression,         \
                            __FILE__, __LINE__)
