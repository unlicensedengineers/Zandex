// The shared library half of cxx-full: what it throws and calls crosses the
// library boundary (type_info and unwinding must agree on both sides).
#include <functional>
#include <stdexcept>

__attribute__((visibility("default"))) void throw_from_library(int kind) {
    if (kind == 1) throw std::runtime_error("from the library");
    throw std::out_of_range("range");
}

__attribute__((visibility("default"))) int run_callback(const std::function<int(int)>& f, int x) {
    return f(x);
}
