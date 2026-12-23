// Minimal fmt/format.h stub - just provide a no-op format function
#ifndef FMT_STUB_H
#define FMT_STUB_H

#include <cstdarg>
#include <cstdio>
#include <string>
#include <utility>

// Minimal format_to implementation that does nothing
namespace fmt {
    template <typename... Args>
    void format_to(void* /*out*/, const char* /*format*/, Args&&... /*args*/) {
        // No-op
    }

    // Overload for FILE* (stderr, stdout) - ignore FILE* and print to stdout
    template <typename... Args>
    void print(FILE* /*stream*/, const char* format, Args&&... args) {
        // Use printf as fallback (prints to stdout)
        printf(format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    void print(const char* format, Args&&... args) {
        // Use printf as fallback
        printf(format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    std::string format(const char* format, Args&&... args) {
        char buffer[1024];
        snprintf(buffer, sizeof(buffer), format, args...);
        return std::string(buffer);
    }
}

#endif // FMT_STUB_H