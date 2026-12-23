#ifndef YARPGEN_GENERATOR_H
#define YARPGEN_GENERATOR_H

#include "expr.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace yarpgen {

enum class Language { C, Cpp };

struct GeneratorConfig {
    std::uint64_t seed = 1;
    Language language = Language::C;
    unsigned functions = 2;
    unsigned statements = 16;
    unsigned expression_depth = 4;
    unsigned max_nesting = 2;
    unsigned globals = 9;
    bool generation_policies = true;
};

enum class StatementKind { Declaration, Assignment, If };

struct Statement {
    StatementKind kind;
    Type type;
    std::string name;
    std::unique_ptr<Expression> expression;
    std::vector<Statement> then_statements;
    std::vector<Statement> else_statements;
};

struct Function {
    std::string name;
    std::vector<Statement> statements;
};

struct Program {
    GeneratorConfig config;
    std::vector<Symbol> initial_globals;
    std::vector<Symbol> final_globals;
    std::vector<Function> functions;
    std::map<std::string, std::uint64_t> stats;
};

Program generate_program(const GeneratorConfig &config);
const char *language_name(Language language);

} // namespace yarpgen

#endif
