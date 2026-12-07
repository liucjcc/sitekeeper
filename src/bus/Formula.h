#pragma once

#include <string>
#include <utility>
#include <vector>

// 公式变量：name 即表达式中的变量名
struct FormulaVar {
    FormulaVar() = default;
    FormulaVar(std::string var_name, double var_value)
        : name(std::move(var_name)), value(var_value) {}

    std::string name;
    double      value = 0.0;
};

/**
 * @brief 按表达式把寄存器原始值变换成工程值。
 * @param[in] expression 公式表达式，变量 x 为寄存器原始值（如 "x*10"）。
 * @param[in] raw        寄存器原始值。
 * @return 工程值；表达式非法时返回 raw（与 ccdas 一致）。
 */
double eval_formula(const std::string& expression, double raw);

/**
 * @brief 多变量公式求值（边缘计算用）。
 * @param[in]  expression 公式表达式，变量名来自 vars（如 "x1+x2"）。
 * @param[in]  vars       变量表。
 * @param[out] result     求值结果。
 * @return 求值成功返回 true；表达式非法或引用未定义变量返回 false。
 */
bool eval_formula(const std::string& expression,
                  const std::vector<FormulaVar>& vars, double& result);
