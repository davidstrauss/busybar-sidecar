#include "../unit_tests.h"
#include <display_sleep/display_sleep_tracker.h>

#define TEST_TIMEOUT_MS (30000UL)
#define TEST_HOLD_MS    (5000UL)

static DisplaySleepTracker tracker;

static void display_sleep_test_setup(void) {
    display_sleep_tracker_init(&tracker, TEST_TIMEOUT_MS, 1000);
}

MU_TEST(display_sleep_test_sleeps_after_timeout) {
    display_sleep_test_setup();

    mu_assert_int_eq(TEST_TIMEOUT_MS, display_sleep_tracker_get_delay_ms(&tracker, 1000));
    mu_assert_int_eq(DisplaySleepActionNone, display_sleep_tracker_on_tick(&tracker, 30999));
    mu_assert_int_eq(DisplaySleepActionSleep, display_sleep_tracker_on_tick(&tracker, 31000));
    mu_assert_int_eq(DisplaySleepActionNone, display_sleep_tracker_on_tick(&tracker, 32000));
    mu_assert_int_eq(
        DISPLAY_SLEEP_TRACKER_NO_DELAY, display_sleep_tracker_get_delay_ms(&tracker, 32000));
}

MU_TEST(display_sleep_test_activity_restarts_timeout) {
    display_sleep_test_setup();

    mu_assert_int_eq(DisplaySleepActionNone, display_sleep_tracker_on_activity(&tracker, 20000));
    mu_assert_int_eq(DisplaySleepActionNone, display_sleep_tracker_on_tick(&tracker, 31000));
    mu_assert_int_eq(DisplaySleepActionSleep, display_sleep_tracker_on_tick(&tracker, 50000));
}

MU_TEST(display_sleep_test_activity_wakes) {
    display_sleep_test_setup();
    display_sleep_tracker_on_tick(&tracker, 31000);

    mu_assert_int_eq(DisplaySleepActionWake, display_sleep_tracker_on_activity(&tracker, 40000));
    mu_assert_int_eq(DisplaySleepActionNone, display_sleep_tracker_on_activity(&tracker, 40001));
    mu_assert_int_eq(DisplaySleepActionSleep, display_sleep_tracker_on_tick(&tracker, 70001));
}

MU_TEST(display_sleep_test_wake_hold) {
    display_sleep_test_setup();
    display_sleep_tracker_on_tick(&tracker, 31000);

    mu_assert_int_eq(
        DisplaySleepActionWake, display_sleep_tracker_on_wake_hold(&tracker, 40000, TEST_HOLD_MS));
    mu_assert_int_eq(DisplaySleepActionNone, display_sleep_tracker_on_tick(&tracker, 44999));
    mu_assert_int_eq(DisplaySleepActionSleep, display_sleep_tracker_on_tick(&tracker, 45000));
}

MU_TEST(display_sleep_test_wake_hold_does_not_shorten) {
    display_sleep_test_setup();
    display_sleep_tracker_on_activity(&tracker, 10000);

    mu_assert_int_eq(
        DisplaySleepActionNone, display_sleep_tracker_on_wake_hold(&tracker, 12000, TEST_HOLD_MS));
    mu_assert_int_eq(DisplaySleepActionNone, display_sleep_tracker_on_tick(&tracker, 39999));
    mu_assert_int_eq(DisplaySleepActionSleep, display_sleep_tracker_on_tick(&tracker, 40000));
}

MU_TEST(display_sleep_test_never) {
    display_sleep_test_setup();

    mu_assert_int_eq(
        DisplaySleepActionNone,
        display_sleep_tracker_set_timeout(&tracker, DISPLAY_SLEEP_TRACKER_TIMEOUT_NEVER_MS, 2000));
    mu_assert_int_eq(DisplaySleepActionNone, display_sleep_tracker_on_tick(&tracker, 900000));
    mu_assert_int_eq(
        DISPLAY_SLEEP_TRACKER_NO_DELAY, display_sleep_tracker_get_delay_ms(&tracker, 900000));
}

MU_TEST(display_sleep_test_set_timeout_wakes) {
    display_sleep_test_setup();
    display_sleep_tracker_on_tick(&tracker, 31000);

    mu_assert_int_eq(
        DisplaySleepActionWake, display_sleep_tracker_set_timeout(&tracker, 15000, 40000));
    mu_assert_int_eq(DisplaySleepActionSleep, display_sleep_tracker_on_tick(&tracker, 55000));
}

MU_TEST(display_sleep_test_tick_counter_wraparound) {
    display_sleep_tracker_init(&tracker, TEST_TIMEOUT_MS, UINT32_MAX - 1000);

    mu_assert_int_eq(DisplaySleepActionNone, display_sleep_tracker_on_tick(&tracker, 100));
    mu_assert_int_eq(
        DisplaySleepActionSleep, display_sleep_tracker_on_tick(&tracker, TEST_TIMEOUT_MS));
}

MU_TEST_SUITE(display_sleep_test_suite) {
    MU_RUN_TEST(display_sleep_test_sleeps_after_timeout);
    MU_RUN_TEST(display_sleep_test_activity_restarts_timeout);
    MU_RUN_TEST(display_sleep_test_activity_wakes);
    MU_RUN_TEST(display_sleep_test_wake_hold);
    MU_RUN_TEST(display_sleep_test_wake_hold_does_not_shorten);
    MU_RUN_TEST(display_sleep_test_never);
    MU_RUN_TEST(display_sleep_test_set_timeout_wakes);
    MU_RUN_TEST(display_sleep_test_tick_counter_wraparound);
}

int run_minunit_display_sleep_test(void) {
    MU_RUN_SUITE(display_sleep_test_suite);
    return MU_EXIT_CODE;
}
