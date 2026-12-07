// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include <exception>
#include <iostream>
#include <string>

#include "test_support.h"

int main()
{
    std::cout << std::unitbuf;  // flush every line so a crash still shows the case
    int failed_cases = 0;
    int total = 0;
    std::cout << "xxhh_edi core tests (" << editest::registry().size() << " cases)\n";
    for (const editest::Case &test : editest::registry()) {
        ++total;
        std::cout << "[ RUN  ] " << test.name << "\n";
        const int before = editest::failures();
        try {
            test.fn();
        }
        catch (const editest::Abort &) {
            // A failed REQUIRE aborts only this case.
        }
        catch (const std::exception &e) {
            ++editest::failures();
            std::cout << "    EXCEPTION: " << e.what() << "\n";
        }
        catch (...) {
            ++editest::failures();
            std::cout << "    EXCEPTION: unknown\n";
        }
        if (editest::failures() == before) {
            std::cout << "[ OK   ] " << test.name << "\n";
        }
        else {
            ++failed_cases;
            std::cout << "[ FAIL ] " << test.name << "\n";
        }
    }
    std::cout << "\n" << (total - failed_cases) << "/" << total << " cases passed, " << editest::failures()
              << " check(s) failed\n";
    if (failed_cases != 0 || editest::failures() != 0) {
        std::cout << "RESULT: FAIL\n";
        return 1;
    }
    std::cout << "RESULT: PASS\n";
    return 0;
}