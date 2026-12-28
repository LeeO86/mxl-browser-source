// SPDX-License-Identifier: MIT
// CEF's renderer, GPU and utility processes (SPEC §2.3): a separate small executable, so
// subprocesses do not run the main binary's static initialisation (nmos-cpp, Boost).
#include "cef/runtime.hpp"

// Chromium forks its processes from a zygote and gives each fork a new stack canary: a protected
// frame that was entered before the fork reports "stack smashing detected" when it returns.
__attribute__((no_stack_protector)) int main(int argc, char** argv)
{
    return mbs::cef::executeSubprocess(argc, argv);
}
