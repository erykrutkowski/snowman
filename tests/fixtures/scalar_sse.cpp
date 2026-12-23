// C linkage keeps the names stable when comparing the generated functions.
extern "C" {
float plus_f(float x, float y) { return x + y; }
double plus_d(double x, double y) { return x + y; }
float minus_f(float x, float y) { return x - y; }
double minus_d(double x, double y) { return x - y; }
float times_f(float x, float y) { return x * y; }
double times_d(double x, double y) { return x * y; }
float ratio_f(float x, float y) { return x / y; }
double ratio_d(double x, double y) { return x / y; }
float root_f(float x) { return __builtin_sqrtf(x); }
double root_d(double x) { return __builtin_sqrt(x); }
float to_f(double x) { return static_cast<float>(x); }
double to_d(float x) { return static_cast<double>(x); }
}
