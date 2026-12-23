#include <cstdio>
#include <type_traits>

struct S {
    unsigned long value : 5;
};

S value = {10};
int zero = 0;

int main() {
    using Result = decltype(zero ? value.value : -4);
    std::printf("signed=%d size=%zu comparison=%d\n",
                std::is_signed<Result>::value ? 1 : 0, sizeof(Result),
                4 >= (zero ? value.value : -4) ? 1 : 0);
    return 0;
}
