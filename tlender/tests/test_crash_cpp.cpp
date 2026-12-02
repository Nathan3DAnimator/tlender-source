// An unhandled C++ exception for the crash report tests (tlender_tests crash-test: the report names its type and what()).
#include <stdexcept>

#pragma warning(disable : 4297) // it throws on purpose (an extern "C" function, assumed not to)

extern "C" __declspec(noinline) void crash_test_cpp_throw(void) {
    throw std::runtime_error("exceção C++ de teste");
}
