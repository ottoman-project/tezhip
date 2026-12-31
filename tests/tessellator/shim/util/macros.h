/* The one macro of Mesa's util/macros.h the pinned reference tessellator uses, for the test-only
 * oracle (tests/tessellator/oracle.cpp): a case it calls unreachable stops the tool. */
#pragma once
#include <stdio.h>
#include <stdlib.h>
#define UNREACHABLE(message) do { fprintf(stderr, "reference tessellator: unreachable: %s\n", message); abort(); } while (0)
