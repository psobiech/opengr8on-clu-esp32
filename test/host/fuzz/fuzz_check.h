/**
 * @file fuzz_check.h
 * @brief Invariant check for the libFuzzer harnesses: a broken invariant is a crash libFuzzer reports.
 */
#pragma once

#define FUZZ_REQUIRE(condition) \
    do {                        \
        if (!(condition)) {     \
            __builtin_trap();   \
        }                       \
    } while (0)
