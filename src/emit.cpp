#include "emit.h"

#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace yarpgen {
namespace {

std::uint64_t hash_mix(std::uint64_t hash, std::uint64_t value) {
    return hash ^ (value + UINT64_C(1099511628211) + (hash << 6U) + (hash >> 2U));
}

std::string c_type(Type type, Language language) {
    if (type == Type::Bool && language == Language::C) {
        return "_Bool";
    }
    return type_name(type);
}

std::string literal(Type type, WideInt value, Language language) {
    const Value normalized = make_value(type, value);
    const std::string rendered_type = c_type(type, language);
    if (type == Type::Bool) {
        return "((" + rendered_type + ")" + (normalized.data == 0 ? "0" : "1") + ")";
    }

    std::string suffix;
    switch (type) {
    case Type::UInt:
    case Type::UChar:
    case Type::UShort:
        suffix = "U";
        break;
    case Type::SLong:
        suffix = "L";
        break;
    case Type::ULong:
        suffix = "UL";
        break;
    case Type::SLongLong:
        suffix = "LL";
        break;
    case Type::ULongLong:
        suffix = "ULL";
        break;
    default:
        break;
    }

    if (is_signed(type) && normalized.data == min_value(type)) {
        return "((" + rendered_type + ")(" + to_string(normalized.data + 1) + suffix + " - 1" +
               suffix + "))";
    }
    return "((" + rendered_type + ")(" + to_string(normalized.data) + suffix + "))";
}

void emit_statement(std::ostringstream &out, const Statement &statement, Language language,
                    unsigned indentation) {
    const std::string indent(indentation * 4U, ' ');
    switch (statement.kind) {
    case StatementKind::Declaration:
        out << indent << c_type(statement.type, language) << ' ' << statement.name << " = "
            << emit_expression(*statement.expression, language) << ";\n";
        break;
    case StatementKind::Assignment:
        out << indent << statement.name << " = " << emit_expression(*statement.expression, language)
            << ";\n";
        break;
    case StatementKind::If:
        out << indent << "if (" << emit_expression(*statement.expression, language) << ") {\n";
        for (const auto &child : statement.then_statements) {
            emit_statement(out, child, language, indentation + 1);
        }
        if (!statement.else_statements.empty()) {
            out << indent << "} else {\n";
            for (const auto &child : statement.else_statements) {
                emit_statement(out, child, language, indentation + 1);
            }
        }
        out << indent << "}\n";
        break;
    }
}

const char *category_name(SymbolCategory category) {
    switch (category) {
    case SymbolCategory::Input:
        return "input";
    case SymbolCategory::Output:
        return "output";
    case SymbolCategory::Mixed:
        return "mixed";
    case SymbolCategory::Local:
        return "local";
    }
    return "unknown";
}

std::string json_string(const std::string &value) {
    std::string result = "\"";
    for (const char character : value) {
        if (character == '\\' || character == '"') {
            result.push_back('\\');
        }
        if (character == '\n' || character == '\r') {
            result.push_back(' ');
        } else {
            result.push_back(character);
        }
    }
    result.push_back('"');
    return result;
}

void write_file(const std::filesystem::path &path, const std::string &contents) {
    std::ofstream output(path);
    if (!output) {
        throw std::runtime_error("cannot open output file: " + path.string());
    }
    output << contents;
    if (!output) {
        throw std::runtime_error("cannot write output file: " + path.string());
    }
}

std::string cpp_array_type(const GlobalObject &object, Language language) {
    const std::string element_type = c_type(object.type, language);
    switch (object.array_representation) {
    case ArrayRepresentation::StdArray:
        return "std::array<" + element_type + ", " + std::to_string(object.length) + ">";
    case ArrayRepresentation::StdVector:
        return "std::vector<" + element_type + ">";
    case ArrayRepresentation::StdValArray:
        return "std::valarray<" + element_type + ">";
    case ArrayRepresentation::CArray:
        break;
    }
    throw std::logic_error("not a standard C++ array representation");
}

void emit_extern_object(std::ostringstream &out, const GlobalObject &object, Language language) {
    out << "extern ";
    switch (object.kind) {
    case GlobalKind::Scalar:
        out << c_type(object.type, language) << ' ' << object.name;
        break;
    case GlobalKind::Array:
        if (object.array_representation == ArrayRepresentation::CArray) {
            out << c_type(object.type, language) << ' ' << object.name << '[' << object.length << ']';
        } else {
            out << cpp_array_type(object, language) << ' ' << object.name;
        }
        break;
    case GlobalKind::Struct:
        out << object.struct_name << ' ' << object.name;
        break;
    case GlobalKind::Pointer:
        out << c_type(object.type, language) << " *" << object.name;
        break;
    }
    out << ";\n";
}

void emit_object_definition(std::ostringstream &out, const Program &program,
                            const GlobalObject &object, std::size_t &value_index) {
    const Language language = program.config.language;
    const auto next_value = [&]() {
        const Symbol &symbol = program.initial_globals.at(value_index++);
        return literal(symbol.type, symbol.value.data, language);
    };
    switch (object.kind) {
    case GlobalKind::Scalar:
        out << c_type(object.type, language) << ' ' << object.name << " = " << next_value() << ";\n";
        break;
    case GlobalKind::Array: {
        if (object.array_representation == ArrayRepresentation::CArray) {
            out << c_type(object.type, language) << ' ' << object.name << '[' << object.length << ']';
        } else {
            out << cpp_array_type(object, language) << ' ' << object.name;
        }
        out << " = ";
        if (object.array_representation == ArrayRepresentation::StdArray) {
            out << '{';
        }
        out << '{';
        for (unsigned element = 0; element < object.length; ++element) {
            if (element != 0) {
                out << ", ";
            }
            out << next_value();
        }
        out << '}';
        if (object.array_representation == ArrayRepresentation::StdArray) {
            out << '}';
        }
        out << ";\n";
        break;
    }
    case GlobalKind::Struct:
        out << object.struct_name << ' ' << object.name << " = {";
        for (unsigned field = 0; field < object.field_types.size(); ++field) {
            if (field != 0) {
                out << ", ";
            }
            out << next_value();
        }
        out << "};\n";
        break;
    case GlobalKind::Pointer:
        ++value_index; // The flattened input value tracks the pointee.
        out << c_type(object.type, language) << " *" << object.name << " = &("
            << object.pointer_target << ");\n";
        break;
    }
}

} // namespace

std::uint64_t program_checksum(const Program &program) {
    std::uint64_t hash = UINT64_C(1469598103934665603);
    for (const auto &symbol : program.final_globals) {
        if (symbol.category == SymbolCategory::Output || symbol.category == SymbolCategory::Mixed) {
            hash = hash_mix(hash, static_cast<std::uint64_t>(symbol.value.data));
        }
    }
    return hash;
}

std::string emit_expression(const Expression &expression, Language language) {
    switch (expression.kind) {
    case ExprKind::Constant:
        return literal(expression.type, expression.evaluated, language);
    case ExprKind::Variable:
        return expression.name;
    case ExprKind::Unary:
        return "(" + std::string(unary_symbol(expression.unary_op)) +
               emit_expression(*expression.lhs, language) + ")";
    case ExprKind::Binary:
        return "(" + emit_expression(*expression.lhs, language) + " " +
               binary_symbol(expression.binary_op) + " " +
               emit_expression(*expression.rhs, language) + ")";
    case ExprKind::Cast:
        return "((" + c_type(expression.type, language) + ")" +
               emit_expression(*expression.lhs, language) + ")";
    case ExprKind::Conditional:
        return "(" + emit_expression(*expression.lhs, language) + " ? " +
               emit_expression(*expression.rhs, language) + " : " +
               emit_expression(*expression.third, language) + ")";
    }
    throw std::logic_error("unknown expression kind");
}

std::string emit_function_source(const Program &program) {
    std::ostringstream out;
    out << "#include \"test.h\"\n\n";
    for (const auto &function : program.functions) {
        out << "void " << function.name << "(void) {\n";
        for (const auto &statement : function.statements) {
            emit_statement(out, statement, program.config.language, 1);
        }
        out << "}\n\n";
    }
    return out.str();
}

std::string emit_driver_source(const Program &program) {
    std::ostringstream out;
    out << "#include <stdint.h>\n#include <stdio.h>\n#include \"test.h\"\n\n";
    std::size_t value_index = 0;
    for (const auto &object : program.objects) {
        emit_object_definition(out, program, object, value_index);
    }
    if (value_index != program.initial_globals.size()) {
        throw std::logic_error("global metadata/value layout mismatch");
    }
    out << "\nstatic uint64_t hash_mix(uint64_t hash, uint64_t value) {\n"
           "    return hash ^ (value + UINT64_C(1099511628211) + (hash << 6) + (hash >> 2));\n"
           "}\n\n"
           "int main(void) {\n"
           "    uint64_t hash = UINT64_C(1469598103934665603);\n";
    for (const auto &function : program.functions) {
        out << "    " << function.name << "();\n";
    }
    for (const auto &symbol : program.initial_globals) {
        if (symbol.category == SymbolCategory::Output || symbol.category == SymbolCategory::Mixed) {
            out << "    hash = hash_mix(hash, (uint64_t)" << symbol.name << ");\n";
        }
    }
    out << "    printf(\"%llu\\n\", (unsigned long long)hash);\n"
           "    return 0;\n"
           "}\n";
    return out.str();
}

std::string emit_header(const Program &program) {
    std::ostringstream out;
    out << "#ifndef YARPGEN_TEST_H\n#define YARPGEN_TEST_H\n\n";
    if (program.config.language == Language::Cpp) {
        for (const auto &object : program.objects) {
            if (object.kind == GlobalKind::Array) {
                switch (object.array_representation) {
                case ArrayRepresentation::StdArray:
                    out << "#include <array>\n";
                    break;
                case ArrayRepresentation::StdVector:
                    out << "#include <vector>\n";
                    break;
                case ArrayRepresentation::StdValArray:
                    out << "#include <valarray>\n";
                    break;
                case ArrayRepresentation::CArray:
                    break;
                }
            }
        }
        out << '\n';
    }
    for (const auto &object : program.objects) {
        if (object.kind != GlobalKind::Struct) {
            continue;
        }
        out << "typedef struct " << object.struct_name << " {\n";
        for (unsigned field = 0; field < object.field_types.size(); ++field) {
            out << "    " << c_type(object.field_types.at(field), program.config.language) << ' '
                << object.field_names.at(field);
            if (object.bitfield_widths.at(field) != 0) {
                out << " : " << object.bitfield_widths.at(field);
            }
            out << ";\n";
        }
        out << "} " << object.struct_name << ";\n\n";
    }
    for (const auto &object : program.objects) {
        emit_extern_object(out, object, program.config.language);
    }
    out << '\n';
    for (const auto &function : program.functions) {
        out << "void " << function.name << "(void);\n";
    }
    out << "\n#endif\n";
    return out.str();
}

std::string emit_manifest(const Program &program) {
    std::ostringstream out;
    out << "{\n"
        << "  \"format\": 1,\n"
        << "  \"seed\": \"" << program.config.seed << "\",\n"
        << "  \"language\": " << json_string(language_name(program.config.language)) << ",\n"
        << "  \"generation_policies\": " << (program.config.generation_policies ? "true" : "false")
        << ",\n"
        << "  \"functions\": " << program.config.functions << ",\n"
        << "  \"statements\": " << program.config.statements << ",\n"
        << "  \"expression_depth\": " << program.config.expression_depth << ",\n"
        << "  \"max_nesting\": " << program.config.max_nesting << ",\n"
        << "  \"expected_checksum\": \"" << program_checksum(program) << "\",\n"
        << "  \"stats\": {\n";
    for (auto iterator = program.stats.begin(); iterator != program.stats.end(); ++iterator) {
        out << "    " << json_string(iterator->first) << ": " << iterator->second;
        if (std::next(iterator) != program.stats.end()) {
            out << ',';
        }
        out << '\n';
    }
    out << "  },\n  \"globals\": [\n";
    for (std::size_t index = 0; index < program.final_globals.size(); ++index) {
        const auto &initial = program.initial_globals.at(index);
        const auto &final = program.final_globals.at(index);
        out << "    {\"name\": " << json_string(final.name) << ", \"type\": "
            << json_string(type_name(final.type)) << ", \"category\": "
            << json_string(category_name(final.category)) << ", \"initial\": \""
            << to_string(initial.value.data) << "\", \"final\": \"" << to_string(final.value.data)
            << "\"}";
        if (index + 1 != program.final_globals.size()) {
            out << ',';
        }
        out << '\n';
    }
    out << "  ]\n}\n";
    return out.str();
}

void write_program(const Program &program, const std::filesystem::path &directory) {
    std::filesystem::create_directories(directory);
    const bool cpp = program.config.language == Language::Cpp;
    write_file(directory / (cpp ? "func.cpp" : "func.c"), emit_function_source(program));
    write_file(directory / (cpp ? "driver.cpp" : "driver.c"), emit_driver_source(program));
    write_file(directory / "test.h", emit_header(program));
    write_file(directory / "manifest.json", emit_manifest(program));
}

} // namespace yarpgen
