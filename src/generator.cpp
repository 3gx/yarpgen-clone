#include "generator.h"

#include <algorithm>
#include <array>
#include <optional>
#include <random>
#include <stdexcept>
#include <utility>

namespace yarpgen {
namespace {

constexpr std::array<Type, 11> kTypes{{
    Type::Bool, Type::SChar, Type::UChar, Type::SShort, Type::UShort, Type::SInt,
    Type::UInt, Type::SLong, Type::ULong, Type::SLongLong, Type::ULongLong,
}};

enum class Context { Generic, Additive, Bitwise, Logical, Multiplicative, Shift, AddMul };
enum class ConstantMode { Normal, All, Half };

const char *context_name(Context context) {
    switch (context) {
    case Context::Generic:
        return "generic";
    case Context::Additive:
        return "additive";
    case Context::Bitwise:
        return "bitwise";
    case Context::Logical:
        return "logical";
    case Context::Multiplicative:
        return "multiplicative";
    case Context::Shift:
        return "shift";
    case Context::AddMul:
        return "additive-multiplicative";
    }
    return "unknown";
}

class Generator {
  public:
    explicit Generator(GeneratorConfig config) : config_(config), random_(config.seed) {
        for (auto &weight : type_weights_) {
            weight = config_.generation_policies ? random_index(24) + 1 : 1;
        }
        for (auto &weight : constant_weights_) {
            weight = config_.generation_policies ? random_index(24) + 1 : 1;
        }
        for (auto &weight : array_representation_weights_) {
            weight = config_.generation_policies ? random_index(24) + 1 : 1;
        }
        for (auto &weight : destination_weights_) {
            weight = config_.generation_policies ? random_index(24) + 1 : 1;
        }
        if (config_.generation_policies) {
            leaf_variable_percent_ = random_index(61) + 20;
            early_leaf_percent_ = random_index(31) + 15;
            unary_weight_ = random_index(18) + 8;
            binary_weight_ = random_index(31) + 35;
            cast_weight_ = random_index(16) + 5;
            conditional_weight_ = random_index(13) + 3;
            cse_reuse_percent_ = random_index(14) + 2;
            cse_store_percent_ = random_index(36) + 10;
            context_switch_percent_ = random_index(28) + 8;
            declaration_percent_ = random_index(36) + 25;
            conditional_statement_percent_ = random_index(21) + 10;
            bitfield_percent_ = random_index(41) + 10;
            at_access_percent_ = random_index(101);
        } else {
            bitfield_percent_ = 30;
        }
        record_parameters();
    }

    Program run() {
        Program program;
        program.config = config_;
        create_globals();
        program.objects = objects_;
        program.initial_globals = environment_.symbols();
        auto globals = program.initial_globals;
        for (unsigned index = 0; index < config_.functions; ++index) {
            environment_ = Environment{};
            for (const auto &symbol : globals) {
                environment_.add(symbol);
            }
            common_subexpressions_.clear();
            Function function;
            function.name = "test_" + std::to_string(index);
            function.statements = generate_block(config_.statements, 0);
            program.functions.push_back(std::move(function));
            globals.clear();
            for (const auto &symbol : environment_.symbols()) {
                if (symbol.global) {
                    globals.push_back(symbol);
                }
            }
        }
        program.final_globals = std::move(globals);
        program.stats = std::move(stats_);
        collect_stats(program);
        return program;
    }

  private:
    unsigned random_index(unsigned limit) {
        if (limit == 0) {
            throw std::logic_error("random choice from empty range");
        }
        return std::uniform_int_distribution<unsigned>(0, limit - 1)(random_);
    }

    bool chance(unsigned percent) { return random_index(100) < percent; }

    template <std::size_t Size>
    unsigned weighted_index(const std::array<std::uint64_t, Size> &weights) {
        std::uint64_t total = 0;
        for (const auto weight : weights) {
            total += weight;
        }
        std::uniform_int_distribution<std::uint64_t> distribution(1, total);
        std::uint64_t selected = distribution(random_);
        for (std::size_t index = 0; index < Size; ++index) {
            if (selected <= weights.at(index)) {
                return static_cast<unsigned>(index);
            }
            selected -= weights.at(index);
        }
        throw std::logic_error("weighted selection failed");
    }

    void record_parameters() {
        stats_["policy.parameter.leaf-variable-percent"] = leaf_variable_percent_;
        stats_["policy.parameter.early-leaf-percent"] = early_leaf_percent_;
        stats_["policy.parameter.unary-weight"] = unary_weight_;
        stats_["policy.parameter.binary-weight"] = binary_weight_;
        stats_["policy.parameter.cast-weight"] = cast_weight_;
        stats_["policy.parameter.conditional-weight"] = conditional_weight_;
        stats_["policy.parameter.cse-reuse-percent"] = cse_reuse_percent_;
        stats_["policy.parameter.cse-store-percent"] = cse_store_percent_;
        stats_["policy.parameter.context-switch-percent"] = context_switch_percent_;
        stats_["policy.parameter.declaration-percent"] = declaration_percent_;
        stats_["policy.parameter.conditional-statement-percent"] = conditional_statement_percent_;
        stats_["policy.parameter.bitfield-percent"] = bitfield_percent_;
        stats_["policy.parameter.at-access-percent"] = at_access_percent_;
    }

    Type random_type() {
        std::uint64_t total = 0;
        for (const auto weight : type_weights_) {
            total += weight;
        }
        std::uniform_int_distribution<std::uint64_t> distribution(1, total);
        std::uint64_t selected = distribution(random_);
        for (std::size_t index = 0; index < kTypes.size(); ++index) {
            if (selected <= type_weights_.at(index)) {
                return kTypes.at(index);
            }
            selected -= type_weights_.at(index);
        }
        throw std::logic_error("type weight selection failed");
    }

    Value random_value(Type type) {
        if (!config_.generation_policies) {
            return from_bits(type, random_());
        }

        Value value = make_value(type, 0);
        const unsigned kind = weighted_index(constant_weights_);
        if (kind == 0) {
            value = make_value(type, std::uniform_int_distribution<int>(-16, 16)(random_));
        } else if (kind == 1) {
            const WideInt boundaries[] = {0, 1, -1, min_value(type), max_value(type),
                                          min_value(type) + 1, max_value(type) - 1};
            value = make_value(type, boundaries[random_index(7)]);
        } else if (kind == 2) {
            std::uint64_t pattern = 0;
            switch (random_index(6)) {
            case 0:
                pattern = 0;
                break;
            case 1:
                pattern = ~std::uint64_t{0};
                break;
            case 2:
                pattern = 0x5555555555555555ULL;
                break;
            case 3:
                pattern = 0xaaaaaaaaaaaaaaaaULL;
                break;
            case 4: {
                const unsigned bits = random_index(63) + 1;
                pattern = (std::uint64_t{1} << bits) - 1U;
                break;
            }
            default: {
                const unsigned bits = random_index(63) + 1;
                pattern = ~((std::uint64_t{1} << bits) - 1U);
                break;
            }
            }
            value = from_bits(type, pattern);
        } else if (kind == 3 && !constants_.empty()) {
            WideInt reused = constants_.at(random_index(static_cast<unsigned>(constants_.size())));
            if (chance(35)) {
                reused = -reused;
            } else if (chance(35)) {
                reused = ~reused;
            }
            value = make_value(type, reused);
            ++stats_["policy.constant-reuse"];
        } else {
            value = from_bits(type, random_());
        }
        if (constants_.size() < 64) {
            constants_.push_back(value.data);
        } else {
            constants_.at(random_index(64)) = value.data;
        }
        return value;
    }

    Context random_context() { return static_cast<Context>(random_index(7)); }

    ConstantMode random_constant_mode() {
        const unsigned selected = random_index(100);
        if (selected < 10) {
            ++stats_["policy.constants.all"];
            return ConstantMode::All;
        }
        if (selected < 30) {
            ++stats_["policy.constants.half"];
            return ConstantMode::Half;
        }
        return ConstantMode::Normal;
    }

    UnaryOp random_unary(Context context) {
        switch (context) {
        case Context::Additive:
        case Context::Multiplicative:
        case Context::AddMul:
            return chance(50) ? UnaryOp::Plus : UnaryOp::Minus;
        case Context::Bitwise:
        case Context::Shift:
            return UnaryOp::BitNot;
        case Context::Logical:
            return UnaryOp::LogicalNot;
        case Context::Generic:
            break;
        }
        return static_cast<UnaryOp>(random_index(4));
    }

    BinaryOp random_binary(Context context) {
        using Ops = std::vector<BinaryOp>;
        static const Ops generic{
            BinaryOp::Add, BinaryOp::Sub, BinaryOp::Mul, BinaryOp::Div, BinaryOp::Rem,
            BinaryOp::Shl, BinaryOp::Shr, BinaryOp::BitAnd, BinaryOp::BitOr, BinaryOp::BitXor,
            BinaryOp::LogicalAnd, BinaryOp::LogicalOr, BinaryOp::Equal, BinaryOp::NotEqual,
            BinaryOp::Less, BinaryOp::LessEqual, BinaryOp::Greater, BinaryOp::GreaterEqual,
        };
        static const Ops additive{BinaryOp::Add, BinaryOp::Sub};
        static const Ops bitwise{BinaryOp::BitAnd, BinaryOp::BitOr, BinaryOp::BitXor};
        static const Ops logical{BinaryOp::LogicalAnd, BinaryOp::LogicalOr, BinaryOp::Equal,
                                 BinaryOp::NotEqual, BinaryOp::Less, BinaryOp::LessEqual,
                                 BinaryOp::Greater, BinaryOp::GreaterEqual};
        static const Ops multiplicative{BinaryOp::Mul, BinaryOp::Div, BinaryOp::Rem};
        static const Ops shift{BinaryOp::Shl, BinaryOp::Shr, BinaryOp::BitAnd,
                               BinaryOp::BitOr, BinaryOp::BitXor};
        static const Ops add_mul{BinaryOp::Add, BinaryOp::Sub, BinaryOp::Mul,
                                 BinaryOp::Div, BinaryOp::Rem};
        const Ops *choices = &generic;
        switch (context) {
        case Context::Additive:
            choices = &additive;
            break;
        case Context::Bitwise:
            choices = &bitwise;
            break;
        case Context::Logical:
            choices = &logical;
            break;
        case Context::Multiplicative:
            choices = &multiplicative;
            break;
        case Context::Shift:
            choices = &shift;
            break;
        case Context::AddMul:
            choices = &add_mul;
            break;
        case Context::Generic:
            break;
        }
        return choices->at(random_index(static_cast<unsigned>(choices->size())));
    }

    std::unique_ptr<Expression> leaf(ConstantMode constant_mode) {
        auto readable = environment_.readable();
        const bool force_constant = constant_mode == ConstantMode::All ||
                                    (constant_mode == ConstantMode::Half && chance(50));
        if (!force_constant && !readable.empty() && chance(leaf_variable_percent_)) {
            return make_variable(*readable.at(random_index(static_cast<unsigned>(readable.size()))));
        }
        const Type type = random_type();
        return make_constant(type, random_value(type).data);
    }

    std::unique_ptr<Expression> raw_expression(unsigned depth, Context context,
                                               ConstantMode constant_mode) {
        if (constant_mode != ConstantMode::All && config_.generation_policies &&
            !common_subexpressions_.empty() && chance(cse_reuse_percent_)) {
            const auto &selected = common_subexpressions_.at(
                random_index(static_cast<unsigned>(common_subexpressions_.size())));
            ++stats_["policy.common-subexpression-reuse"];
            return clone_expression(*selected);
        }
        if (depth == 0 || chance(early_leaf_percent_)) {
            return leaf(constant_mode);
        }
        if (config_.generation_policies && chance(context_switch_percent_)) {
            context = random_context();
            ++stats_[std::string("policy.context.") + context_name(context)];
        }

        const std::array<std::uint64_t, 4> weights{
            unary_weight_, binary_weight_, cast_weight_, conditional_weight_};
        switch (weighted_index(weights)) {
        case 0:
            return make_unary(random_unary(context),
                              raw_expression(depth - 1, context, constant_mode));
        case 1:
            return make_binary(random_binary(context),
                               raw_expression(depth - 1, context, constant_mode),
                               raw_expression(depth - 1, context, constant_mode));
        case 2:
            return make_cast(random_type(), raw_expression(depth - 1, context, constant_mode));
        default:
            return make_conditional(raw_expression(depth - 1, context, constant_mode),
                                    raw_expression(depth - 1, context, constant_mode),
                                    raw_expression(depth - 1, context, constant_mode));
        }
    }

    std::unique_ptr<Expression> expression(unsigned depth, std::optional<Type> desired = std::nullopt) {
        auto result = raw_expression(
            depth,
            config_.generation_policies ? random_context() : Context::Generic,
            config_.generation_policies ? random_constant_mode() : ConstantMode::Normal);
        analyze_expression(result, environment_);
        if (desired.has_value()) {
            result = make_cast(*desired, std::move(result));
            analyze_expression(result, environment_);
        }
        if (config_.generation_policies && result->kind == ExprKind::Binary &&
            chance(cse_store_percent_)) {
            if (common_subexpressions_.size() >= 32) {
                common_subexpressions_.erase(common_subexpressions_.begin());
            }
            common_subexpressions_.push_back(clone_expression(*result));
        }
        return result;
    }

    Statement declaration() {
        Statement statement{StatementKind::Declaration, random_type(), {}, nullptr, {}, {}};
        statement.name = "l" + std::to_string(next_local_++);
        statement.expression = expression(config_.expression_depth, statement.type);
        environment_.add({statement.name, statement.type, expression_value(*statement.expression),
                          SymbolCategory::Local, scope_, false});
        return statement;
    }

    Statement assignment() {
        auto writable = environment_.writable();
        const std::array<SymbolCategory, 3> categories{
            SymbolCategory::Output, SymbolCategory::Mixed, SymbolCategory::Local};
        const SymbolCategory desired = categories.at(weighted_index(destination_weights_));
        std::vector<const Symbol *> preferred;
        for (const auto *symbol : writable) {
            if (symbol->category == desired) {
                preferred.push_back(symbol);
            }
        }
        if (!preferred.empty()) {
            writable = std::move(preferred);
        }
        const Symbol *target = writable.at(random_index(static_cast<unsigned>(writable.size())));
        Statement statement{StatementKind::Assignment, target->type, target->name, nullptr, {}, {}};
        statement.expression = expression(config_.expression_depth, target->type);
        environment_.set(target->name, expression_value(*statement.expression));
        return statement;
    }

    Statement conditional(unsigned nesting) {
        Statement statement{StatementKind::If, Type::SInt, {}, nullptr, {}, {}};
        statement.expression = expression(config_.expression_depth);
        const bool selected = statement.expression->evaluated != 0;
        const Environment base = environment_;
        common_subexpressions_.clear();

        ++scope_;
        statement.then_statements = generate_block(random_index(3) + 1, nesting + 1);
        Environment then_environment = environment_;
        then_environment.prune(scope_ - 1);

        environment_ = base;
        common_subexpressions_.clear();
        if (chance(60)) {
            statement.else_statements = generate_block(random_index(3) + 1, nesting + 1);
        }
        Environment else_environment = environment_;
        else_environment.prune(scope_ - 1);
        --scope_;

        environment_ = selected ? std::move(then_environment) : std::move(else_environment);
        common_subexpressions_.clear();
        return statement;
    }

    std::vector<Statement> generate_block(unsigned count, unsigned nesting) {
        std::vector<Statement> statements;
        for (unsigned index = 0; index < count; ++index) {
            if (nesting < config_.max_nesting && chance(conditional_statement_percent_)) {
                statements.push_back(conditional(nesting));
            } else if (chance(declaration_percent_)) {
                statements.push_back(declaration());
            } else {
                statements.push_back(assignment());
            }
        }
        return statements;
    }

    void add_scalar(unsigned index, SymbolCategory category) {
        GlobalObject object{GlobalKind::Scalar, "g" + std::to_string(index), category, random_type()};
        environment_.add({object.name, object.type, random_value(object.type), category, 0, true});
        objects_.push_back(std::move(object));
        ++stats_["globals.scalar"];
    }

    void add_array(unsigned index, SymbolCategory category) {
        GlobalObject object{GlobalKind::Array, "g" + std::to_string(index), category, random_type()};
        object.length = random_index(7) + 2;
        if (config_.language == Language::Cpp) {
            object.array_representation =
                static_cast<ArrayRepresentation>(weighted_index(array_representation_weights_));
            object.use_at = (object.array_representation == ArrayRepresentation::StdArray ||
                             object.array_representation == ArrayRepresentation::StdVector) &&
                            chance(at_access_percent_);
        }
        for (unsigned element = 0; element < object.length; ++element) {
            Symbol symbol{array_access(object, element), object.type, random_value(object.type),
                          category, 0, true};
            symbol.addressable = !(object.array_representation == ArrayRepresentation::StdVector &&
                                   object.type == Type::Bool);
            environment_.add(std::move(symbol));
        }
        objects_.push_back(std::move(object));
        ++stats_["globals.array"];
    }

    void add_struct(unsigned index, SymbolCategory category) {
        GlobalObject object{GlobalKind::Struct, "g" + std::to_string(index), category, Type::SInt};
        object.struct_name = "S" + std::to_string(index);
        const unsigned fields = random_index(4) + 1;
        for (unsigned field = 0; field < fields; ++field) {
            Type type = random_type();
            unsigned bitfield_width = 0;
            if (category == SymbolCategory::Input && chance(bitfield_percent_)) {
                if (config_.language == Language::C) {
                    type = chance(50) ? Type::SInt : Type::UInt;
                } else if (type == Type::Bool) {
                    type = Type::SInt;
                }
                const unsigned maximum_width = std::min(10U, bit_width(type) - 1U);
                bitfield_width = random_index(maximum_width - 3U) + 4U;
            }
            object.field_names.push_back("f" + std::to_string(field));
            object.field_types.push_back(type);
            object.bitfield_widths.push_back(bitfield_width);
            Value value = random_value(type);
            if (bitfield_width != 0) {
                value = make_value(type, is_signed(type)
                                               ? static_cast<int>(random_index(15)) - 7
                                               : static_cast<int>(random_index(15)));
            }
            // All generated bitfields are narrow enough for int to represent
            // every value, so C and C++ integral promotion produces int.
            const Type access_type = bitfield_width == 0 ? type : Type::SInt;
            Symbol symbol{field_access(object, field), access_type, value, category, 0, true};
            symbol.addressable = bitfield_width == 0;
            environment_.add(std::move(symbol));
        }
        objects_.push_back(std::move(object));
        ++stats_["globals.struct"];
    }

    void add_pointer(unsigned index) {
        std::vector<const Symbol *> targets;
        for (const auto &symbol : environment_.symbols()) {
            if (symbol.global && symbol.category == SymbolCategory::Input && symbol.addressable &&
                symbol.name.rfind("(*", 0) != 0) {
                targets.push_back(&symbol);
            }
        }
        if (targets.empty()) {
            add_scalar(index, SymbolCategory::Input);
            return;
        }
        const Symbol *target = targets.at(random_index(static_cast<unsigned>(targets.size())));
        GlobalObject object{GlobalKind::Pointer, "g" + std::to_string(index),
                            SymbolCategory::Input, target->type};
        object.pointer_target = target->name;
        environment_.add({"(*" + object.name + ")", object.type, target->value,
                          SymbolCategory::Input, 0, true});
        objects_.push_back(std::move(object));
        ++stats_["globals.pointer"];
    }

    void create_globals() {
        for (unsigned index = 0; index < config_.globals; ++index) {
            const auto category = static_cast<SymbolCategory>(index % 3);
            if (index < 3) {
                add_scalar(index, category);
                continue;
            }
            switch ((index - 3) % 4) {
            case 0:
                add_scalar(index, category);
                break;
            case 1:
                add_array(index, category);
                break;
            case 2:
                add_struct(index, category);
                break;
            default:
                add_pointer(index);
                break;
            }
        }
    }

    static void collect_expression_stats(const Expression &expression,
                                         std::map<std::string, std::uint64_t> &stats) {
        ++stats["expressions.total"];
        switch (expression.kind) {
        case ExprKind::Constant:
            ++stats["expressions.constant"];
            break;
        case ExprKind::Variable:
            ++stats["expressions.variable"];
            break;
        case ExprKind::Unary:
            ++stats[std::string("operator.unary.") + unary_symbol(expression.unary_op)];
            break;
        case ExprKind::Binary:
            ++stats[std::string("operator.binary.") + binary_symbol(expression.binary_op)];
            break;
        case ExprKind::Cast:
            ++stats["expressions.cast"];
            break;
        case ExprKind::Conditional:
            ++stats["expressions.conditional"];
            break;
        }
        if (expression.lhs != nullptr) {
            collect_expression_stats(*expression.lhs, stats);
        }
        if (expression.rhs != nullptr) {
            collect_expression_stats(*expression.rhs, stats);
        }
        if (expression.third != nullptr) {
            collect_expression_stats(*expression.third, stats);
        }
    }

    static void collect_statement_stats(const Statement &statement,
                                        std::map<std::string, std::uint64_t> &stats) {
        switch (statement.kind) {
        case StatementKind::Declaration:
            ++stats["statements.declaration"];
            break;
        case StatementKind::Assignment:
            ++stats["statements.assignment"];
            break;
        case StatementKind::If:
            ++stats["statements.if"];
            break;
        }
        if (statement.expression != nullptr) {
            collect_expression_stats(*statement.expression, stats);
        }
        for (const auto &child : statement.then_statements) {
            collect_statement_stats(child, stats);
        }
        for (const auto &child : statement.else_statements) {
            collect_statement_stats(child, stats);
        }
    }

    static void collect_stats(Program &program) {
        program.stats["policies.enabled"] = program.config.generation_policies ? 1 : 0;
        for (const auto &function : program.functions) {
            for (const auto &statement : function.statements) {
                collect_statement_stats(statement, program.stats);
            }
        }
    }

    GeneratorConfig config_;
    std::mt19937_64 random_;
    Environment environment_;
    std::vector<GlobalObject> objects_;
    std::array<std::uint64_t, 11> type_weights_{};
    std::array<std::uint64_t, 6> constant_weights_{};
    std::array<std::uint64_t, 4> array_representation_weights_{};
    std::array<std::uint64_t, 3> destination_weights_{};
    std::vector<WideInt> constants_;
    std::vector<std::unique_ptr<Expression>> common_subexpressions_;
    std::map<std::string, std::uint64_t> stats_;
    unsigned next_local_ = 0;
    unsigned scope_ = 0;
    unsigned leaf_variable_percent_ = 55;
    unsigned early_leaf_percent_ = 28;
    unsigned unary_weight_ = 18;
    unsigned binary_weight_ = 54;
    unsigned cast_weight_ = 13;
    unsigned conditional_weight_ = 7;
    unsigned cse_reuse_percent_ = 0;
    unsigned cse_store_percent_ = 0;
    unsigned context_switch_percent_ = 0;
    unsigned declaration_percent_ = 45;
    unsigned conditional_statement_percent_ = 20;
    unsigned bitfield_percent_ = 30;
    unsigned at_access_percent_ = 50;
};

} // namespace

std::string array_access(const GlobalObject &object, unsigned index) {
    return object.name + (object.use_at ? ".at(" : "[") + std::to_string(index) +
           (object.use_at ? ")" : "]");
}

std::string field_access(const GlobalObject &object, unsigned index) {
    return object.name + "." + object.field_names.at(index);
}

Program generate_program(const GeneratorConfig &config) {
    if (config.functions == 0 || config.statements == 0 || config.globals < 3) {
        throw std::invalid_argument("functions/statements must be positive and at least 3 globals required");
    }
    return Generator(config).run();
}

const char *language_name(Language language) { return language == Language::C ? "c" : "c++"; }

} // namespace yarpgen
