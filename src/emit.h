#ifndef YARPGEN_EMIT_H
#define YARPGEN_EMIT_H

#include "generator.h"

#include <cstdint>
#include <filesystem>
#include <string>

namespace yarpgen {

std::uint64_t program_checksum(const Program &program);
std::string emit_expression(const Expression &expression, Language language);
std::string emit_function_source(const Program &program);
std::string emit_driver_source(const Program &program);
std::string emit_header(const Program &program);
std::string emit_manifest(const Program &program);
void write_program(const Program &program, const std::filesystem::path &directory);

} // namespace yarpgen

#endif
