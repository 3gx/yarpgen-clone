#ifndef YARPGEN_GENERATOR_H
#define YARPGEN_GENERATOR_H

#include "expr.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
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

enum class GlobalKind { Scalar, Array, Struct, Pointer };
enum class ArrayRepresentation { CArray, StdArray, StdVector, StdValArray };

struct GlobalObject {
    GlobalObject(GlobalKind object_kind, std::string object_name, SymbolCategory object_category,
                 Type object_type)
        : kind(object_kind), name(std::move(object_name)), category(object_category), type(object_type) {}

    GlobalKind kind;
    std::string name;
    SymbolCategory category;
    Type type;
    unsigned length = 0;
    ArrayRepresentation array_representation = ArrayRepresentation::CArray;
    bool use_at = false;
    std::string struct_name;
    std::vector<std::string> field_names;
    std::vector<Type> field_types;
    std::vector<unsigned> bitfield_widths;
    std::string pointer_target;
};

struct Program {
    GeneratorConfig config;
    std::vector<GlobalObject> objects;
    std::vector<Symbol> initial_globals;
    std::vector<Symbol> final_globals;
    std::vector<Function> functions;
    std::map<std::string, std::uint64_t> stats;
};

std::string array_access(const GlobalObject &object, unsigned index);
std::string field_access(const GlobalObject &object, unsigned index);

Program generate_program(const GeneratorConfig &config);
const char *language_name(Language language);

} // namespace yarpgen

#endif
