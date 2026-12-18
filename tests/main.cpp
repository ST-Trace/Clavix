#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest.h>

#include "clavix/platform/Log.hpp"

int main(int argc, char** argv) {
    // Spawned back-end coroutines log failures through quill. Give the log a
    // backend like the editor does, so those paths behave identically here.
    Clavix::Platform::StartLogging(Clavix::Platform::DefaultLogPath());

    doctest::Context context;
    context.applyCommandLine(argc, argv);
    const auto status = context.run();

    Clavix::Platform::StopLogging();
    return status;
}
