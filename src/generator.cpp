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
        if (config_.language == Language::C) {
            type_weights_.at(0) = 0;
        }
    }

    Program run() {
        Program program;
        program.config = config_;
        create_globals();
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
        const unsigned kind = random_index(6);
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

    std::unique_ptr<Expression> leaf() {
        auto readable = environment_.readable();
        if (!readable.empty() && chance(55)) {
            return make_variable(*readable.at(random_index(static_cast<unsigned>(readable.size()))));
        }
        const Type type = random_type();
        return make_constant(type, random_value(type).data);
    }

    std::unique_ptr<Expression> raw_expression(unsigned depth, Context context) {
        if (config_.generation_policies && !common_subexpressions_.empty() && chance(7)) {
            const auto &selected = common_subexpressions_.at(
                random_index(static_cast<unsigned>(common_subexpressions_.size())));
            ++stats_["policy.common-subexpression-reuse"];
            return clone_expression(*selected);
        }
        if (depth == 0 || chance(28)) {
            return leaf();
        }
        if (config_.generation_policies && chance(18)) {
            context = random_context();
            ++stats_[std::string("policy.context.") + context_name(context)];
        }

        const unsigned kind = random_index(100);
        if (kind < 18) {
            return make_unary(random_unary(context), raw_expression(depth - 1, context));
        }
        if (kind < 72) {
            return make_binary(random_binary(context), raw_expression(depth - 1, context),
                               raw_expression(depth - 1, context));
        }
        if (kind < 85) {
            return make_cast(random_type(), raw_expression(depth - 1, context));
        }
        if (kind < 92) {
            return make_conditional(raw_expression(depth - 1, context),
                                    raw_expression(depth - 1, context),
                                    raw_expression(depth - 1, context));
        }
        return leaf();
    }

    std::unique_ptr<Expression> expression(unsigned depth, std::optional<Type> desired = std::nullopt) {
        auto result = raw_expression(depth, config_.generation_policies ? random_context() : Context::Generic);
        analyze_expression(result, environment_);
        if (desired.has_value()) {
            result = make_cast(*desired, std::move(result));
            analyze_expression(result, environment_);
        }
        if (config_.generation_policies && result->kind == ExprKind::Binary && chance(25)) {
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
            if (nesting < config_.max_nesting && chance(20)) {
                statements.push_back(conditional(nesting));
            } else if (chance(45)) {
                statements.push_back(declaration());
            } else {
                statements.push_back(assignment());
            }
        }
        return statements;
    }

    void create_globals() {
        for (unsigned index = 0; index < config_.globals; ++index) {
            const Type type = random_type();
            const auto category = static_cast<SymbolCategory>(index % 3);
            environment_.add({"g" + std::to_string(index), type, random_value(type), category, 0, true});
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
    std::array<std::uint64_t, 11> type_weights_{};
    std::vector<WideInt> constants_;
    std::vector<std::unique_ptr<Expression>> common_subexpressions_;
    std::map<std::string, std::uint64_t> stats_;
    unsigned next_local_ = 0;
    unsigned scope_ = 0;
};

} // namespace

Program generate_program(const GeneratorConfig &config) {
    if (config.functions == 0 || config.statements == 0 || config.globals < 3) {
        throw std::invalid_argument("functions/statements must be positive and at least 3 globals required");
    }
    return Generator(config).run();
}

const char *language_name(Language language) { return language == Language::C ? "c" : "c++"; }

} // namespace yarpgen
