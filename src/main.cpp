#include "emit.h"
#include "generator.h"

#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void print_help(std::ostream &out) {
    out << "Usage: yarpgen [options]\n"
           "Generate a deterministic, loop-free C/C++ compiler test.\n\n"
           "  --seed N             Random seed (default: 1)\n"
           "  --output DIR         Output directory (default: generated)\n"
           "  --language c|cpp     Generated language (default: c)\n"
           "  --functions N        Test functions, 1..32 (default: 2)\n"
           "  --statements N       Top-level statements per function (default: 16)\n"
           "  --expr-depth N       Maximum expression depth, 0..16 (default: 4)\n"
           "  --max-nesting N      Maximum conditional nesting, 0..8 (default: 2)\n"
           "  --globals N          Global scalar count, 3..128 (default: 9)\n"
           "  --no-policies        Disable generation policies\n"
           "  --version            Print version\n"
           "  --help               Print this help\n";
}

std::uint64_t parse_u64(const std::string &text, const char *option) {
    if (text.empty() || text.front() == '-') {
        throw std::invalid_argument(std::string("invalid unsigned value for ") + option);
    }
    std::size_t consumed = 0;
    const auto value = std::stoull(text, &consumed);
    if (consumed != text.size()) {
        throw std::invalid_argument(std::string("invalid unsigned value for ") + option);
    }
    return value;
}

unsigned bounded_u64(const std::string &text, const char *option, unsigned minimum,
                     unsigned maximum) {
    const auto value = parse_u64(text, option);
    if (value < minimum || value > maximum) {
        throw std::invalid_argument(std::string(option) + " must be in " + std::to_string(minimum) +
                                    ".." + std::to_string(maximum));
    }
    return static_cast<unsigned>(value);
}

} // namespace

int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        std::cout << "yarpgen-reimpl 0.1.0\n";
        return 0;
    }
    if (argc == 1 || (argc == 2 && std::string_view(argv[1]) == "--help")) {
        print_help(std::cout);
        return 0;
    }

    try {
        yarpgen::GeneratorConfig config;
        std::filesystem::path output = "generated";
        for (int index = 1; index < argc; ++index) {
            const std::string argument = argv[index];
            if (argument == "--no-policies") {
                config.generation_policies = false;
                continue;
            }
            if (index + 1 >= argc) {
                throw std::invalid_argument("missing value for " + argument);
            }
            const std::string value = argv[++index];
            if (argument == "--seed") {
                config.seed = parse_u64(value, "--seed");
            } else if (argument == "--output") {
                output = value;
            } else if (argument == "--language") {
                if (value == "c") {
                    config.language = yarpgen::Language::C;
                } else if (value == "cpp" || value == "c++") {
                    config.language = yarpgen::Language::Cpp;
                } else {
                    throw std::invalid_argument("--language must be c or cpp");
                }
            } else if (argument == "--functions") {
                config.functions = bounded_u64(value, "--functions", 1, 32);
            } else if (argument == "--statements") {
                config.statements = bounded_u64(value, "--statements", 1, 1000);
            } else if (argument == "--expr-depth") {
                config.expression_depth = bounded_u64(value, "--expr-depth", 0, 16);
            } else if (argument == "--max-nesting") {
                config.max_nesting = bounded_u64(value, "--max-nesting", 0, 8);
            } else if (argument == "--globals") {
                config.globals = bounded_u64(value, "--globals", 3, 128);
            } else {
                throw std::invalid_argument("unknown option: " + argument);
            }
        }

        const auto program = yarpgen::generate_program(config);
        yarpgen::write_program(program, output);
        std::cout << "generated seed=" << config.seed << " language="
                  << yarpgen::language_name(config.language) << " output=" << output.string()
                  << " expected_checksum=" << yarpgen::program_checksum(program) << '\n';
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "error: " << error.what() << '\n';
        print_help(std::cerr);
        return 2;
    }
}
