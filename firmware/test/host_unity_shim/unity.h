#pragma once

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_unity_failures = 0;
static int g_unity_tests = 0;

void setUp();
void tearDown();

#define UNITY_BEGIN() (g_unity_failures = 0, g_unity_tests = 0)
#define UNITY_END() (printf("\n%d Tests %d Failures 0 Ignored\n", g_unity_tests, g_unity_failures), g_unity_failures ? 1 : 0)

#define RUN_TEST(fn) do { \
    setUp(); \
    int before = g_unity_failures; \
    fn(); \
    tearDown(); \
    ++g_unity_tests; \
    printf("%s:%s\n", #fn, (g_unity_failures == before) ? "PASS" : "FAIL"); \
} while (0)

#define TEST_ASSERT_TRUE(cond) do { if (!(cond)) { fprintf(stderr, "FAIL line %d: expected true\n", __LINE__); ++g_unity_failures; return; } } while (0)
#define TEST_ASSERT_FALSE(cond) do { if ((cond)) { fprintf(stderr, "FAIL line %d: expected false\n", __LINE__); ++g_unity_failures; return; } } while (0)
#define TEST_ASSERT_EQUAL_INT(exp, act) do { if ((long long)(exp) != (long long)(act)) { fprintf(stderr, "FAIL line %d: expected %lld got %lld\n", __LINE__, (long long)(exp), (long long)(act)); ++g_unity_failures; return; } } while (0)
#define TEST_ASSERT_EQUAL_UINT8(exp, act) TEST_ASSERT_EQUAL_INT((exp), (act))
#define TEST_ASSERT_EQUAL_STRING(exp, act) do { if (strcmp((exp), (act)) != 0) { fprintf(stderr, "FAIL line %d: expected '%s' got '%s'\n", __LINE__, (exp), (act)); ++g_unity_failures; return; } } while (0)
#define TEST_ASSERT_FLOAT_WITHIN(delta, exp, act) do { if (fabsf((float)(exp) - (float)(act)) > (float)(delta)) { fprintf(stderr, "FAIL line %d: expected %f got %f\n", __LINE__, (double)(exp), (double)(act)); ++g_unity_failures; return; } } while (0)
