#include "value.h"

#include <array>
#include <limits>
#include <stdexcept>

namespace yarpgen {
namespace {

const std::array<TypeInfo, 11> kTypes{{
    {Type::Bool, "bool", 1, 0, false},
    {Type::SChar, "signed char", 8, 1, true},
    {Type::UChar, "unsigned char", 8, 1, false},
    {Type::SShort, "short", 16, 2, true},
    {Type::UShort, "unsigned short", 16, 2, false},
    {Type::SInt, "int", 32, 3, true},
    {Type::UInt, "unsigned int", 32, 3, false},
    {Type::SLong, "long", 64, 4, true},
    {Type::ULong, "unsigned long", 64, 4, false},
    {Type::SLongLong, "long long", 64, 5, true},
    {Type::ULongLong, "unsigned long long", 64, 5, false},
}};

std::uint64_t width_mask(Type type) {
    const unsigned width = bit_width(type);
    if (width >= 64) {
        return std::numeric_limits<std::uint64_t>::max();
    }
    return (std::uint64_t{1} << width) - 1U;
}

Type unsigned_version(Type type) {
    switch (type) {
    case Type::Bool:
    case Type::UChar:
    case Type::UShort:
    case Type::UInt:
    case Type::ULong:
    case Type::ULongLong:
        return type;
    case Type::SChar:
        return Type::UChar;
    case Type::SShort:
        return Type::UShort;
    case Type::SInt:
        return Type::UInt;
    case Type::SLong:
        return Type::ULong;
    case Type::SLongLong:
        return Type::ULongLong;
    }
    throw std::logic_error("unknown integer type");
}

OperationResult undefined(Type type) {
    return {type, 0, OperationStatus::UndefinedBehavior};
}

} // namespace

const TypeInfo &type_info(Type type) {
    return kTypes.at(static_cast<std::size_t>(type));
}

unsigned bit_width(Type type) { return type_info(type).width; }
unsigned integer_rank(Type type) { return type_info(type).rank; }
bool is_signed(Type type) { return type_info(type).is_signed; }
const char *type_name(Type type) { return type_info(type).name; }

Type promote(Type type) {
    return integer_rank(type) < integer_rank(Type::SInt) ? Type::SInt : type;
}

Type common_type(Type lhs, Type rhs) {
    lhs = promote(lhs);
    rhs = promote(rhs);
    if (lhs == rhs) {
        return lhs;
    }
    if (is_signed(lhs) == is_signed(rhs)) {
        return integer_rank(lhs) > integer_rank(rhs) ? lhs : rhs;
    }

    const Type unsigned_type = is_signed(lhs) ? rhs : lhs;
    const Type signed_type = is_signed(lhs) ? lhs : rhs;
    if (integer_rank(unsigned_type) >= integer_rank(signed_type)) {
        return unsigned_type;
    }
    if (bit_width(signed_type) > bit_width(unsigned_type)) {
        return signed_type;
    }
    return unsigned_version(signed_type);
}

Value make_value(Type type, WideInt value) {
    if (type == Type::Bool) {
        return {type, value == 0 ? 0 : 1};
    }
    return from_bits(type, static_cast<std::uint64_t>(value));
}

Value from_bits(Type type, std::uint64_t bits) {
    if (type == Type::Bool) {
        return {type, bits == 0 ? 0 : 1};
    }
    bits &= width_mask(type);
    if (!is_signed(type)) {
        return {type, static_cast<WideInt>(bits)};
    }

    const unsigned width = bit_width(type);
    const std::uint64_t sign = std::uint64_t{1} << (width - 1U);
    if ((bits & sign) == 0) {
        return {type, static_cast<WideInt>(bits)};
    }
    return {type, -1 - static_cast<WideInt>(width_mask(type) ^ bits)};
}

std::uint64_t to_bits(Value value) {
    if (value.type == Type::Bool) {
        return value.data == 0 ? 0U : 1U;
    }
    return static_cast<std::uint64_t>(value.data) & width_mask(value.type);
}

WideInt min_value(Type type) {
    if (type == Type::Bool || !is_signed(type)) {
        return 0;
    }
    return -(static_cast<WideInt>(1) << (bit_width(type) - 1U));
}

WideInt max_value(Type type) {
    if (type == Type::Bool) {
        return 1;
    }
    if (is_signed(type)) {
        return (static_cast<WideInt>(1) << (bit_width(type) - 1U)) - 1;
    }
    if (bit_width(type) == 64) {
        return static_cast<WideInt>(std::numeric_limits<std::uint64_t>::max());
    }
    return (static_cast<WideInt>(1) << bit_width(type)) - 1;
}

std::string to_string(WideInt value) {
    if (value == 0) {
        return "0";
    }
    const bool negative = value < 0;
    UWideInt magnitude = static_cast<UWideInt>(value);
    if (negative) {
        magnitude = static_cast<UWideInt>(-(value + 1));
        ++magnitude;
    }
    std::string result;
    while (magnitude != 0) {
        const unsigned digit = static_cast<unsigned>(magnitude % 10U);
        result.insert(result.begin(), static_cast<char>('0' + digit));
        magnitude /= 10U;
    }
    if (negative) {
        result.insert(result.begin(), '-');
    }
    return result;
}

std::string to_string(Value value) { return to_string(value.data); }

Value result_value(const OperationResult &result) {
    return make_value(result.result_type, result.value);
}

OperationResult evaluate_unary(UnaryOp op, Value operand) {
    if (op == UnaryOp::LogicalNot) {
        return {Type::SInt, operand.data == 0 ? 1 : 0, OperationStatus::Defined};
    }

    operand = make_value(promote(operand.type), operand.data);
    const Type result_type = operand.type;
    switch (op) {
    case UnaryOp::Plus:
        return {result_type, operand.data, OperationStatus::Defined};
    case UnaryOp::Minus:
        if (is_signed(result_type)) {
            if (operand.data == min_value(result_type)) {
                return undefined(result_type);
            }
            return {result_type, -operand.data, OperationStatus::Defined};
        }
        return {result_type,
                from_bits(result_type, std::uint64_t{0} - to_bits(operand)).data,
                OperationStatus::Defined};
    case UnaryOp::BitNot:
        return {result_type, from_bits(result_type, ~to_bits(operand)).data,
                OperationStatus::Defined};
    case UnaryOp::LogicalNot:
        break;
    }
    throw std::logic_error("unknown unary operator");
}

OperationResult evaluate_binary(BinaryOp op, Value lhs, Value rhs) {
    if (op == BinaryOp::LogicalAnd || op == BinaryOp::LogicalOr) {
        const bool left = lhs.data != 0;
        const bool right = rhs.data != 0;
        const bool value = op == BinaryOp::LogicalAnd ? (left && right) : (left || right);
        return {Type::SInt, value ? 1 : 0, OperationStatus::Defined};
    }

    if (op == BinaryOp::Shl || op == BinaryOp::Shr) {
        lhs = make_value(promote(lhs.type), lhs.data);
        rhs = make_value(promote(rhs.type), rhs.data);
        const Type result_type = lhs.type;
        const WideInt count = rhs.data;
        if (count < 0 || count >= bit_width(result_type)) {
            return undefined(result_type);
        }
        const unsigned shift = static_cast<unsigned>(count);
        if (!is_signed(result_type)) {
            const std::uint64_t bits = to_bits(lhs);
            const std::uint64_t shifted = op == BinaryOp::Shl ? bits << shift : bits >> shift;
            return {result_type, from_bits(result_type, shifted).data, OperationStatus::Defined};
        }
        if (op == BinaryOp::Shr) {
            if (lhs.data < 0) {
                return {result_type, 0, OperationStatus::ImplementationDefined};
            }
            return {result_type, lhs.data >> shift, OperationStatus::Defined};
        }
        if (lhs.data < 0 || lhs.data > (max_value(result_type) >> shift)) {
            return undefined(result_type);
        }
        return {result_type, from_bits(result_type, to_bits(lhs) << shift).data,
                OperationStatus::Defined};
    }

    const Type result_type = common_type(lhs.type, rhs.type);
    lhs = make_value(result_type, lhs.data);
    rhs = make_value(result_type, rhs.data);

    switch (op) {
    case BinaryOp::Add:
    case BinaryOp::Sub: {
        if (!is_signed(result_type)) {
            const std::uint64_t value = op == BinaryOp::Add
                                            ? to_bits(lhs) + to_bits(rhs)
                                            : to_bits(lhs) - to_bits(rhs);
            return {result_type, from_bits(result_type, value).data, OperationStatus::Defined};
        }
        const WideInt value = op == BinaryOp::Add ? lhs.data + rhs.data : lhs.data - rhs.data;
        if (value < min_value(result_type) || value > max_value(result_type)) {
            return undefined(result_type);
        }
        return {result_type, value, OperationStatus::Defined};
    }
    case BinaryOp::Mul:
        if (!is_signed(result_type)) {
            return {result_type, from_bits(result_type, to_bits(lhs) * to_bits(rhs)).data,
                    OperationStatus::Defined};
        } else {
            const std::int64_t left = static_cast<std::int64_t>(lhs.data);
            const std::int64_t right = static_cast<std::int64_t>(rhs.data);
            const std::int64_t minimum = static_cast<std::int64_t>(min_value(result_type));
            const std::int64_t maximum = static_cast<std::int64_t>(max_value(result_type));
            bool overflow = (left == minimum && right == -1) ||
                            (right == minimum && left == -1);
            if (!overflow && left > 0) {
                overflow = right > 0 ? left > maximum / right
                                     : right < 0 && right < minimum / left;
            } else if (!overflow && left < 0) {
                overflow = right > 0 ? left < minimum / right
                                     : right < 0 && right < maximum / left;
            }
            if (overflow) {
                return undefined(result_type);
            }
            return {result_type, static_cast<WideInt>(left * right), OperationStatus::Defined};
        }
    case BinaryOp::Div:
    case BinaryOp::Rem:
        if (rhs.data == 0 ||
            (is_signed(result_type) && lhs.data == min_value(result_type) && rhs.data == -1)) {
            return undefined(result_type);
        }
        return {result_type, op == BinaryOp::Div ? lhs.data / rhs.data : lhs.data % rhs.data,
                OperationStatus::Defined};
    case BinaryOp::BitAnd:
    case BinaryOp::BitOr:
    case BinaryOp::BitXor: {
        std::uint64_t value = 0;
        if (op == BinaryOp::BitAnd) {
            value = to_bits(lhs) & to_bits(rhs);
        } else if (op == BinaryOp::BitOr) {
            value = to_bits(lhs) | to_bits(rhs);
        } else {
            value = to_bits(lhs) ^ to_bits(rhs);
        }
        return {result_type, from_bits(result_type, value).data, OperationStatus::Defined};
    }
    case BinaryOp::Equal:
    case BinaryOp::NotEqual:
    case BinaryOp::Less:
    case BinaryOp::LessEqual:
    case BinaryOp::Greater:
    case BinaryOp::GreaterEqual: {
        bool value = false;
        if (op == BinaryOp::Equal) {
            value = lhs.data == rhs.data;
        } else if (op == BinaryOp::NotEqual) {
            value = lhs.data != rhs.data;
        } else if (op == BinaryOp::Less) {
            value = lhs.data < rhs.data;
        } else if (op == BinaryOp::LessEqual) {
            value = lhs.data <= rhs.data;
        } else if (op == BinaryOp::Greater) {
            value = lhs.data > rhs.data;
        } else {
            value = lhs.data >= rhs.data;
        }
        return {Type::SInt, value ? 1 : 0, OperationStatus::Defined};
    }
    case BinaryOp::Shl:
    case BinaryOp::Shr:
    case BinaryOp::LogicalAnd:
    case BinaryOp::LogicalOr:
        break;
    }
    throw std::logic_error("unknown binary operator");
}

const char *unary_symbol(UnaryOp op) {
    switch (op) {
    case UnaryOp::Plus:
        return "+";
    case UnaryOp::Minus:
        return "-";
    case UnaryOp::BitNot:
        return "~";
    case UnaryOp::LogicalNot:
        return "!";
    }
    throw std::logic_error("unknown unary operator");
}

const char *binary_symbol(BinaryOp op) {
    switch (op) {
    case BinaryOp::Add:
        return "+";
    case BinaryOp::Sub:
        return "-";
    case BinaryOp::Mul:
        return "*";
    case BinaryOp::Div:
        return "/";
    case BinaryOp::Rem:
        return "%";
    case BinaryOp::Shl:
        return "<<";
    case BinaryOp::Shr:
        return ">>";
    case BinaryOp::BitAnd:
        return "&";
    case BinaryOp::BitOr:
        return "|";
    case BinaryOp::BitXor:
        return "^";
    case BinaryOp::LogicalAnd:
        return "&&";
    case BinaryOp::LogicalOr:
        return "||";
    case BinaryOp::Equal:
        return "==";
    case BinaryOp::NotEqual:
        return "!=";
    case BinaryOp::Less:
        return "<";
    case BinaryOp::LessEqual:
        return "<=";
    case BinaryOp::Greater:
        return ">";
    case BinaryOp::GreaterEqual:
        return ">=";
    }
    throw std::logic_error("unknown binary operator");
}

} // namespace yarpgen
