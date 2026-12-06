#pragma once

#include <string>

/**
 * @brief 按表达式把寄存器原始值变换成工程值。
 * @param[in] expression 公式表达式；当前为占位实现，忽略内容。
 * @param[in] raw        寄存器原始值。
 * @return 工程值；当前实现恒返回 -9999.99（哨兵值，提示公式未接入）。
 */
double eval_formula(const std::string& expression, double raw);
