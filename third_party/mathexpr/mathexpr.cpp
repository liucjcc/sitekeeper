#include "mathexpr.h"
#include <iostream>
#include "exprtk.hpp"
#include "math_expr.h"

static char expr_parser_error_buffer[1024] = {0};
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