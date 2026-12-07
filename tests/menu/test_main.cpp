// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include <exception>
#include <iostream>
#include <string>

#include "test_harness.h"

int main()
{
    std::cout << std::unitbuf;
    int failed_cases = 0;
    int total = 0;
    std::cout << "xxhh_edi menu tests (" << menutest::registry().size() << " cases)\n";
    for (const menutest::Case &test : menutest::registry()) {
        ++total;
        std::cout << "[ RUN  ] " << test.name << "\n";
        const int before = menutest::failures();
        try {
            test.fn();
        }
        catch (const menutest::Abort &) {
            // A failed REQUIRE aborts only this case.
        }
        catch (const std::exception &e) {
            ++menutest::failures();
            std::cout << "    EXCEPTION: " << e.what() << "\n";
        }
        catch (...) {
            ++menutest::failures();
            std::cout << "    EXCEPTION: unknown\n";
        }
        if (menutest::failures() == before) {
            std::cout << "[ OK   ] " << test.name << "\n";
        }
        else {
            ++failed_cases;
            std::cout << "[ FAIL ] " << test.name << "\n";
        }
    }
    std::cout << "\n" << (total - failed_cases) << "/" << total << " cases passed, " << menutest::failures()
              << " check(s) failed\n";
    if (failed_cases != 0 || menutest::failures() != 0) {
        std::cout << "RESULT: FAIL\n";
        return 1;
    }
    std::cout << "RESULT: PASS\n";
    return 0;
}