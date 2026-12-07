#include "math_expr.h"
#include "expr.h"

struct nop_context {
    void* p;
};
static void user_func_nop_cleanup(struct expr_func* f, void* c) {
    (void)f;
    struct nop_context* nop = (struct nop_context*)c;
    free(nop->p);
}
static float user_func_nop(struct expr_func* f, vec_expr_t* args, void* c) {
    (void)args;
    struct nop_context* nop = (struct nop_context*)c;
    if (f->ctxsz == 0) {
        free(nop->p);
        return 0;
    }
    if (nop->p == NULL) {
        nop->p = malloc(10000);
    }
    return 0;
}

static float user_func_add(struct expr_func* f, vec_expr_t* args, void* c) {
    (void)f, (void)c;
    float a = expr_eval(&vec_nth(args, 0));
    float b = expr_eval(&vec_nth(args, 1));
    return a + b;
}

static float user_func_next(struct expr_func* f, vec_expr_t* args, void* c) {
    (void)f, (void)c;
    float a = expr_eval(&vec_nth(args, 0));
    return a + 1;
}

static float user_func_print(struct expr_func* f, vec_expr_t* args, void* c) {
    (void)f, (void)c;
    int i;
    struct expr e;
    fprintf(stderr, ">> ");
    vec_foreach(args, e, i) { fprintf(stderr, "%f ", expr_eval(&e)); }
    fprintf(stderr, "\n");
    return 0;
}

static struct expr_func user_funcs[] = {
    {"nop", user_func_nop, user_func_nop_cleanup, sizeof(struct nop_context)},
    {"add", user_func_add, NULL, 0},
    {"next", user_func_next, NULL, 0},
    {"print", user_func_print, NULL, 0},
    {NULL, NULL, NULL, 0},
};


double expr_value(const char* s, var_t* vars, int count, int* success)
{
    double y = -999999.0;
    *success = 0;
    struct expr_var_list expr_vars = { 0 };
    for (int i = 0; i < count; i++) {
        struct expr_var* x = expr_var(&expr_vars, vars[i].name, strlen(vars[i].name));
        x->value = vars[i].value;
        //printf("-->%d: %s %f\n", i, x->name, x->value);
    }
    struct expr* e = expr_create(s, strlen(s), &expr_vars, user_funcs);
    if (e == NULL) {
        //printf("%s FAILURE: %s returned NULL\n", __func__, s);
    }
    else {
        *success = 1;
        y = expr_eval(e);
        //printf("%s %s SUCCESS: y=%f\n", __func__, s, y);
    }
    expr_destroy(e, &expr_vars);
    return y;
}

int  expr_status(const char* s, var_t* vars, int count, int* success)
{
    double value = expr_value(s, vars, count, success);
    if (fabs(value) < 0.00001f) 
        return 0;
    else 
        return (int)value;
}

int add(int a, int b) {
    return a + b;
}