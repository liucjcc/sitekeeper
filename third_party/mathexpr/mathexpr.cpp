#include "mathexpr.h"
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include "exprtk.hpp"
#include "math_expr.h"

static char expr_parser_error_buffer[1024] = {0};

namespace {

struct CachedExpression {
	exprtk::symbol_table<double> symbol_table;
	exprtk::expression<double>   expression;
	std::vector<double>          slots;   // 与变量名序列一一对应的变量槽
	bool                         valid = false;
};

std::mutex g_cache_mutex;
std::map<std::string, std::shared_ptr<CachedExpression>> g_cache;

std::string make_cache_key(const std::string& expr, const std::vector<expr_var_t>& vars) {
	std::string key = expr;
	key.push_back('\x01');
	for (const auto& v : vars) {
		key += v.name;
		key.push_back('\x1f');
	}
	return key;
}

} // namespace

double mathexpr::value_cached(const std::string expr, std::vector<expr_var_t> vars, bool& success)
{
	std::lock_guard<std::mutex> lock(g_cache_mutex);

	const std::string key = make_cache_key(expr, vars);
	auto it = g_cache.find(key);
	if (it == g_cache.end()) {
		typedef exprtk::parser<double> parser_t;
		std::shared_ptr<CachedExpression> entry(new CachedExpression());
		entry->slots.resize(vars.size(), 0.0);
		for (size_t i = 0; i < vars.size(); ++i) {
			entry->symbol_table.add_variable(vars[i].name, entry->slots[i]);
		}
		entry->expression.register_symbol_table(entry->symbol_table);
		parser_t parser;
		entry->valid = parser.compile(expr, entry->expression);
		it = g_cache.emplace(key, std::move(entry)).first;
	}

	CachedExpression& entry = *it->second;
	if (!entry.valid) {
		success = false;
		return -999999.0;
	}
	for (size_t i = 0; i < vars.size(); ++i) {
		entry.slots[i] = vars[i].value;
	}
	success = true;
	return entry.expression.value();
}

double mathexpr::value(const std::string expr, std::vector<expr_var_t> vars, bool& success)
{
	typedef exprtk::parser<double>       parser_t;
	typedef exprtk::symbol_table<double> symbol_table_t;
	typedef exprtk::expression<double>   expression_t;

	double y = -999999.0;
	success = false;
	parser_t parser;
	expression_t expression;
	const std::string bsm_model_program = expr;
	symbol_table_t symbol_table;
	for (int i = 0; i < vars.size(); i++) {
		symbol_table.add_variable(vars[i].name, vars[i].value);
	}
	expression.register_symbol_table(symbol_table);
	bool compiled = parser.compile(bsm_model_program, expression);
	if (compiled) {
		success = true;
		y = expression.value();
		//std::cout << __FUNCTION__ << " y=" << y << std::endl;
	}
	else {
		std::string err = parser.error();
	    size_t l = std::min((size_t)1023, err.length());
		memcpy(expr_parser_error_buffer, err.c_str(), l);
		expr_parser_error_buffer[l] = '\0';
	}
	return y;
}

int mathexpr::logical(const std::string expr, std::vector<expr_var_t> vars, bool& success)
{
	int y = -1;
	var_t* var_list = (var_t*)malloc(vars.size() * sizeof(var_t));
	if (var_list) {
		std::vector<expr_var_t>::iterator it = vars.begin();
		var_t* ptr = var_list;
		while (it != vars.end()) {
			strcpy(ptr->name, it->name.c_str());
			ptr->value = it->value;
			++ptr;
			++it;
		}
		int ok;
		y = expr_status(expr.c_str(), var_list, vars.size(), &ok);
		if (ok == 0) {
			sprintf(expr_parser_error_buffer, "FAILURE: %s returned NULL.", expr.c_str());
		}
		success = ok;
		free(var_list);
	}
	return y;
}

const std::string mathexpr::last_error()
{
	return std::string(expr_parser_error_buffer);
}