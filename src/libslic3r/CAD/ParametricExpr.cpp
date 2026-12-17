#include "ParametricExpr.hpp"

#include "libslic3r/LocalesUtils.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace Slic3r {

namespace {

constexpr double DEG = 3.14159265358979323846 / 180.0;
constexpr int    MAX_DEPTH = 100;

bool is_digit(char c) { return c >= '0' && c <= '9'; }
// Bytes of a multi-byte UTF-8 character count as letters, so "diâmetro" is a name.
bool is_name_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (unsigned char) c >= 0x80; }
bool is_name_char(char c) { return is_name_start(c) || is_digit(c); }

class Parser
{
public:
    Parser(const std::string& text, const ParametricVariables& variables) : m_text(text), m_variables(variables) {}

    double parse()
    {
        skip();
        if (at_end())
            throw ParametricError("expr_empty");
        const double v = ternary();
        if (!at_end())
            fail();
        if (!std::isfinite(v))
            throw ParametricError("expr_not_finite", m_text);
        return v;
    }

private:
    // Bounds the recursion: a pasted run of thousands of '(' must not exhaust the stack.
    struct Nesting
    {
        explicit Nesting(Parser& p) : parser(p)
        {
            if (++parser.m_depth > MAX_DEPTH)
                parser.fail();
        }
        ~Nesting() { --parser.m_depth; }
        Parser& parser;
    };

    [[noreturn]] void fail() const { throw ParametricError("expr_syntax", m_text); }
    bool at_end() const { return m_pos >= m_text.size(); }
    char peek(size_t ahead = 0) const { return m_pos + ahead < m_text.size() ? m_text[m_pos + ahead] : '\0'; }
    void skip() { while (!at_end() && (peek() == ' ' || peek() == '\t')) ++m_pos; }
    bool accept(const char* token)
    {
        const std::string t(token);
        if (m_text.compare(m_pos, t.size(), t) != 0)
            return false;
        m_pos += t.size();
        skip();
        return true;
    }

    double ternary()
    {
        Nesting nesting(*this);
        const double condition = comparison();
        if (!accept("?"))
            return condition;
        const double a = ternary();
        if (!accept(":"))
            fail();
        const double b = ternary();
        return condition != 0. ? a : b;
    }

    double comparison()
    {
        const double a = sum();
        if (accept("<=")) return a <= sum() ? 1. : 0.;
        if (accept(">=")) return a >= sum() ? 1. : 0.;
        if (accept("==")) return std::abs(a - sum()) < 1e-9 ? 1. : 0.;
        if (accept("!=")) return std::abs(a - sum()) < 1e-9 ? 0. : 1.;
        if (accept("<"))  return a < sum() ? 1. : 0.;
        if (accept(">"))  return a > sum() ? 1. : 0.;
        return a;
    }

    double sum()
    {
        double v = product();
        for (;;) {
            if (accept("+"))      v += product();
            else if (accept("-")) v -= product();
            else return v;
        }
    }

    double divisor()
    {
        const double d = unary();
        if (d == 0.)
            throw ParametricError("expr_div_zero", m_text);
        return d;
    }

    double product()
    {
        double v = unary();
        for (;;) {
            if (accept("*"))      v *= unary();
            else if (accept("/")) v /= divisor();
            else if (accept("%")) v = std::fmod(v, divisor());
            else return v;
        }
    }

    // -2^2 is -4, as in written maths.
    double unary()
    {
        Nesting nesting(*this);
        if (accept("-")) return -unary();
        if (accept("+")) return unary();
        const double base = primary();
        return accept("^") ? std::pow(base, unary()) : base;
    }

    double number()
    {
        std::string digits;
        while (is_digit(peek())) digits += m_text[m_pos++];
        if (peek() == '.' || (peek() == ',' && m_parens == 0 && is_digit(peek(1)))) {
            ++m_pos;
            digits += '.';
            while (is_digit(peek())) digits += m_text[m_pos++];
        }
        if (digits == ".")
            fail();
        skip();
        return atof_decimal_point(digits);
    }

    double primary()
    {
        if (is_digit(peek()) || peek() == '.')
            return number();
        if (accept("(")) {
            ++m_parens;
            const double v = ternary();
            --m_parens;
            if (!accept(")"))
                fail();
            return v;
        }
        if (!is_name_start(peek()))
            fail();
        std::string name;
        while (is_name_char(peek())) name += m_text[m_pos++];
        skip();
        if (peek() != '(')
            return name == "pi" ? 180. * DEG : m_variables.value(name);

        ++m_parens;
        accept("(");
        std::vector<double> args;
        if (!accept(")")) {
            do
                args.push_back(ternary());
            while (accept(";") || accept(","));
            if (!accept(")"))
                fail();
        }
        --m_parens;
        return call(name, args);
    }

    double call(const std::string& name, const std::vector<double>& a) const
    {
        if (a.size() == 1) {
            if (name == "sin")   return std::sin(a[0] * DEG);
            if (name == "cos")   return std::cos(a[0] * DEG);
            if (name == "tan")   return std::tan(a[0] * DEG);
            if (name == "asin")  return std::asin(a[0]) / DEG;
            if (name == "acos")  return std::acos(a[0]) / DEG;
            if (name == "atan")  return std::atan(a[0]) / DEG;
            if (name == "sqrt")  return std::sqrt(a[0]);
            if (name == "abs")   return std::abs(a[0]);
            if (name == "round") return std::round(a[0]);
            if (name == "floor") return std::floor(a[0]);
            if (name == "ceil")  return std::ceil(a[0]);
        }
        if (a.size() == 2 && name == "atan2") return std::atan2(a[0], a[1]) / DEG;
        if (a.size() == 3 && name == "if")    return a[0] != 0. ? a[1] : a[2];
        if (!a.empty() && name == "min") return *std::min_element(a.begin(), a.end());
        if (!a.empty() && name == "max") return *std::max_element(a.begin(), a.end());
        throw ParametricError("expr_function", name);
    }

    const std::string&         m_text;
    const ParametricVariables& m_variables;
    size_t                     m_pos{0};
    int                        m_parens{0};
    int                        m_depth{0};
};

} // namespace

bool ParametricVariables::is_valid_name(const std::string& name)
{
    return !name.empty() && name != "pi" && is_name_start(name.front()) && std::all_of(name.begin(), name.end(), is_name_char);
}

void ParametricVariables::set(const std::string& name, const std::string& expression)
{
    m_expressions[name] = expression;
    m_values.clear();
}

double ParametricVariables::value(const std::string& name) const
{
    if (auto it = m_values.find(name); it != m_values.end())
        return it->second;
    const auto it = m_expressions.find(name);
    if (it == m_expressions.end())
        throw ParametricError("expr_unknown", name);
    if (std::find(m_evaluating.begin(), m_evaluating.end(), name) != m_evaluating.end())
        throw ParametricError("expr_cycle", name);
    if (m_evaluating.size() >= size_t(MAX_DEPTH))
        throw ParametricError("expr_syntax", name);

    struct Evaluating
    {
        std::vector<std::string>& stack;
        ~Evaluating() { stack.pop_back(); }
    };
    m_evaluating.push_back(name);
    Evaluating guard{m_evaluating};
    const double v = evaluate(it->second);
    m_values[name] = v;
    return v;
}

double ParametricVariables::evaluate(const std::string& expression) const { return Parser(expression, *this).parse(); }

} // namespace Slic3r
