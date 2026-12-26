// tiny functions to derive machine-code encodings for hand-emitted stencils
static long long add_st(long long *sp) { sp[-2] = sp[-2] + sp[-1]; return 0; } // not used directly
__attribute__((noinline)) long long st_add(long long *stk, int top) { long long b=stk[top-1], a=stk[top-2]; stk[top-2]=a+b; return top-1; }
__attribute__((noinline)) long long st_sub(long long *stk, int top) { long long b=stk[top-1], a=stk[top-2]; stk[top-2]=a-b; return top-1; }
__attribute__((noinline)) long long st_mul(long long *stk, int top) { long long b=stk[top-1], a=stk[top-2]; stk[top-2]=a*b; return top-1; }
__attribute__((noinline)) long long st_div(long long *stk, int top) { long long b=stk[top-1], a=stk[top-2]; stk[top-2]=a/b; return top-1; }
__attribute__((noinline)) long long st_neg(long long *stk, int top) { stk[top-1] = -stk[top-1]; return top; }
