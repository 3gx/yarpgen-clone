#include "emit.h"
#include "generator.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>

using namespace yarpgen;

namespace {
int failures = 0;

void check(bool condition, const std::string &message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

void test_determinism() {
    GeneratorConfig config;
    config.seed = 123456;
    config.functions = 3;
    config.statements = 20;
    const auto first = generate_program(config);
    const auto second = generate_program(config);
    check(program_checksum(first) == program_checksum(second), "same seed has same checksum");
    check(emit_function_source(first) == emit_function_source(second),
          "same seed emits identical function source");
    check(emit_driver_source(first) == emit_driver_source(second),
          "same seed emits identical driver source");
    check(emit_manifest(first) == emit_manifest(second), "same seed emits identical manifest");
}

void test_seed_corpus() {
    for (std::uint64_t seed = 0; seed != 64; ++seed) {
        for (bool policies : {false, true}) {
            GeneratorConfig config;
            config.seed = seed;
            config.language = seed % 2 == 0 ? Language::C : Language::Cpp;
            config.generation_policies = policies;
            config.functions = 2;
            config.statements = 12;
            config.globals = 12;
            const auto program = generate_program(config);
            check(program.objects.size() == config.globals, "global object count");
            check(program.initial_globals.size() >= config.globals, "initial flattened global count");
            check(program.final_globals.size() == program.initial_globals.size(),
                  "final flattened global count");
            check(program.stats.at("expressions.total") > 0, "generated expressions are counted");
            check(program.stats.at("policies.enabled") == (policies ? 1U : 0U),
                  "policy mode is recorded");
            for (const auto &symbol : program.final_globals) {
                check(symbol.value.data >= min_value(symbol.type) &&
                          symbol.value.data <= max_value(symbol.type),
                      "final global value is in range");
            }
            for (const auto &object : program.objects) {
                if (object.kind != GlobalKind::Struct) {
                    continue;
                }
                for (unsigned field = 0; field < object.field_types.size(); ++field) {
                    if (object.bitfield_widths.at(field) == 0) {
                        continue;
                    }
                    const std::string name = field_access(object, field);
                    const auto found = std::find_if(
                        program.final_globals.begin(), program.final_globals.end(),
                        [&](const Symbol &symbol) { return symbol.name == name; });
                    check(found != program.final_globals.end() && found->type == Type::SInt,
                          "narrow bitfield reads promote to int");
                }
            }
            check(!emit_function_source(program).empty(), "function source is nonempty");
            check(!emit_driver_source(program).empty(), "driver source is nonempty");
            check(!emit_manifest(program).empty(), "manifest is nonempty");
        }
    }
}
} // namespace

int main() {
    test_determinism();
    test_seed_corpus();
    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "generator tests passed\n";
    return EXIT_SUCCESS;
}
