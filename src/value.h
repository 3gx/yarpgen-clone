#ifndef YARPGEN_VALUE_H
#define YARPGEN_VALUE_H

#include <cstdint>
#include <string>

namespace yarpgen {

__extension__ typedef __int128 WideInt;
__extension__ typedef unsigned __int128 UWideInt;

enum class Type {
    Bool,
    SChar,
    UChar,
    SShort,
    UShort,
    SInt,
    UInt,
    SLong,
    ULong,
    SLongLong,
    ULongLong,
};

struct TypeInfo {
    Type type;
    const char *name;
    unsigned width;
    unsigned rank;
    bool is_signed;
};

const TypeInfo &type_info(Type type);
unsigned bit_width(Type type);
unsigned integer_rank(Type type);
bool is_signed(Type type);
const char *type_name(Type type);
Type promote(Type type);
Type common_type(Type lhs, Type rhs);

struct Value {
    Type type;
    WideInt data;
};

Value make_value(Type type, WideInt value);
Value from_bits(Type type, std::uint64_t bits);
std::uint64_t to_bits(Value value);
WideInt min_value(Type type);
WideInt max_value(Type type);
std::string to_string(WideInt value);
std::string to_string(Value value);

enum class UnaryOp { Plus, Minus, BitNot, LogicalNot };
enum class BinaryOp {
    Add,
    Sub,
    Mul,
    Div,
    Rem,
    Shl,
    Shr,
    BitAnd,
    BitOr,
    BitXor,
    LogicalAnd,
    LogicalOr,
    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
};

enum class OperationStatus { Defined, UndefinedBehavior, ImplementationDefined };

struct OperationResult {
    Type result_type;
    WideInt value;
    OperationStatus status;
};

OperationResult evaluate_unary(UnaryOp op, Value operand);
OperationResult evaluate_binary(BinaryOp op, Value lhs, Value rhs);
Value result_value(const OperationResult &result);

const char *unary_symbol(UnaryOp op);
const char *binary_symbol(BinaryOp op);

} // namespace yarpgen

#endif
