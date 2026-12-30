// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

#include <stdio.h>

int main(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

#if defined(SC_FIXTURE_MESSAGE)
    puts(SC_FIXTURE_MESSAGE);
#else
    puts("SCBuildTest tiny console program");
#endif
    return 0;
}
