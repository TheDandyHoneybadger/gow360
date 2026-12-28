// The console's toolchain keeps thread_local storage under one pthread key and the destructors of what is in it under
// another, and xsdk ends a thread's keys in the order they were made. The storage's comes first by itself, so a
// thread_local vector would be destroyed after its memory was freed. Making the destructors' key before anything touches
// a thread_local puts the two in the right order.
#include <cxxabi.h>

extern "C" char p3fes360_thread_exit_order;  // the link asks for this name, which brings the file in
char p3fes360_thread_exit_order;

namespace {
struct FirstKey {
    FirstKey() { abi::__cxa_thread_atexit([](void*) {}, nullptr, nullptr); }
};
[[gnu::init_priority(101)]] FirstKey first_key;
}  // namespace
