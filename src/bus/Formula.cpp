#include "bus/Formula.h"

#include <vector>

#include "mathexpr/mathexpr.h"

bool eval_formula(const std::string& expression,
                  const std::vector<FormulaVar>& vars, double& result) {
    std::vector<expr_var_t> expr_vars;
    expr_vars.reserve(vars.size());
    for (const auto& var : vars) {
        expr_vars.emplace_back(var.name, var.value);
    }
    bool ok = true;
    result = mathexpr::value(expression, expr_vars, ok);
    return ok;
}

double eval_formula(const std::string& expression, double raw) {
    double result = raw;
    if (!eval_formula(expression, std::vector<FormulaVar>{{"x", raw}}, result)) {
        return raw;   // 求值失败保留原值（与 ccdas 一致）
    }
    return result;
}
