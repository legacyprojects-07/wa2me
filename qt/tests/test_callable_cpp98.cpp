#include "callable.h"
#include <cstdio>

struct Fn0 { int *count; explicit Fn0(int *p) : count(p) {} void operator()() { ++*count; } };
struct Fn1 { int operator()(int x) { return x + 1; } };
struct Fn2 { int operator()(int x, int y) { return x + y; } };
struct Fn3 { int operator()(int x, int y, int z) { return x + y + z; } };

int main() {
    int count = 0;
    wa::function<void()> empty;
    if (empty || empty.valid()) return 1;
    empty();
    wa::function<void()> f0 = Fn0(&count);
    wa::function<void()> copy = f0;
    f0.clear();
    copy();
    if (count != 1 || f0 || !copy) return 2;
    f0 = copy;
    f0();
    if (count != 2) return 3;
    wa::function<int(int)> f1 = Fn1();
    wa::function<int(int, int)> f2 = Fn2();
    wa::function<int(int, int, int)> f3 = Fn3();
    if (f1(3) != 4 || f2(3, 4) != 7 || f3(3, 4, 5) != 12) return 4;
    std::puts("C++98 callback tests passed");
    return 0;
}
