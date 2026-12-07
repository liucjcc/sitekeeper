#ifndef MATH_EXPR_H
#define MATH_EXPR_H

#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#else
#endif

typedef struct tag_var{
	char      name[32];
	double    value;
}var_t;

#ifdef __cplusplus
extern "C" {
#endif
	int add(int a, int b);
	double expr_value(const char*, var_t*, int, int*);
    int expr_status(const char*, var_t*, int, int*);
#ifdef __cplusplus
}
#endif

#endif // MATH_EXPR_H
