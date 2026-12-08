#ifndef MATHEXPR_H
#define MATHEXPR_H

#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif

#include <string>
#include <vector>

struct expr_var_t {
	std::string name;
	double value;
	expr_var_t(std::string var, double val) {
		name = var;
		value = val;
	}
};

class EXPORT mathexpr
{
public:
	mathexpr() {};
	virtual ~mathexpr() {};
	static double value(const std::string, std::vector<expr_var_t>, bool&);
	// 带编译缓存的求值：表达式+变量名序列只编译一次，高频轮询场景用（线程安全）
	static double value_cached(const std::string, std::vector<expr_var_t>, bool&);
	static int logical(const std::string, std::vector<expr_var_t>, bool&);
	static const std::string last_error();
};

#endif //MATHEXPR_H

