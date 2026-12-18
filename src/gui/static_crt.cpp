#include <setjmp.h>

extern "C" {
extern decltype(&longjmp) const __imp_longjmp = &longjmp;
}
