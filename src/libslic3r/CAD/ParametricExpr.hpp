#pragma once

#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Slic3r {

// What went wrong in the Object Design tab, as a stable code the page translates and an untranslated
// detail (a variable or a field name) it can quote.
class ParametricError : public std::runtime_error
{
public:
    explicit ParametricError(std::string code, std::string detail = {})
        : std::runtime_error(detail.empty() ? code : code + ": " + detail), code(std::move(code)), detail(std::move(detail))
    {}
    std::string code;
    std::string detail;
};

// The named variables of a parametric document. Each is an expression that may use the others, in
// any order; a cycle is an error of the variables on it, not of the whole document.
//
// Syntax: + - * / % ^, comparisons (1 or 0), cond ? a : b, pi, and sin cos tan asin acos atan atan2
// (degrees) sqrt abs min max round floor ceil if. Arguments are separated by ';' or ','. Outside
// parentheses a ',' between digits is a decimal comma, so "12,5" reads as it is typed in pt-BR.
class ParametricVariables
{
public:
    // Later definitions of the same name win.
    void set(const std::string& name, const std::string& expression);

    double value(const std::string& name) const;        // throws ParametricError
    double evaluate(const std::string& expression) const; // throws ParametricError

    static bool is_valid_name(const std::string& name);

private:
    std::map<std::string, std::string>   m_expressions;
    mutable std::map<std::string, double> m_values;
    mutable std::vector<std::string>      m_evaluating;
};

} // namespace Slic3r

