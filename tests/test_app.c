#include "test_framework.h"
#include "fake_i2c.h"
#include "fake_platform.h"
#include "mpu6050.h"
#include "app.h"
#include <string.h>

static fake_i2c_t imu;

static void set_accel_raw(int16_t ax, int16_t ay, int16_t az)
{
    uint8_t *r = &imu.regs[MPU6050_REG_ACCEL_XOUT_H];
    r[0] = (uint8_t)((uint16_t)ax >> 8); r[1] = (uint8_t)ax;
    r[2] = (uint8_t)((uint16_t)ay >> 8); r[3] = (uint8_t)ay;
    r[4] = (uint8_t)((uint16_t)az >> 8); r[5] = (uint8_t)az;
}

static void setup(void)
{
    fake_i2c_reset(&imu, MPU6050_ADDR_AD0_LOW);
    imu.regs[MPU6050_REG_WHO_AM_I] = 0x68;
    set_accel_raw(0, 0, 16384);             /* плата лежить рівно: 1 g по Z */
    fake_plat_reset(&imu);
}

static void run_steps(int n)
{
    int i;
    for (i = 0; i < n; i++) {
        fake_plat_millis += 5;
        app_step();
    }
}

static void test_selftest_passes_with_healthy_hardware(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    CHECK_EQ(fake_plat_servo_us, 1500);     /* після самоперевірки серво в нейтралі */
}

static void test_sensor_missing_keeps_servo_neutral(void)
{
    setup();
    imu.regs[MPU6050_REG_WHO_AM_I] = 0x00;  /* чужий або відсутній чип */
    CHECK(app_init() > 0);
    fake_plat_servo_calls = 0;
    set_accel_raw(-8192, 0, 14189);
    run_steps(50);
    CHECK_EQ(fake_plat_servo_calls, 0);     /* FR-02: серво не рухається */
}

static void test_tilt_moves_servo_with_gain_one(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    set_accel_raw(-8192, 0, 14189);         /* нахил приблизно 30 градусів */
    run_steps(40);
    /* 30 градусів * 1.0 -> 1500 + 30 * 500/90 = 1667 мкс */
    CHECK_NEAR(fake_plat_servo_us, 1667, 8); /* крок запису 8 мкс */
}

static void test_gain_potentiometer_scales_angle(void)
{
    setup();
    fake_plat_adc = 4095;                   /* підсилення 2.0 */
    CHECK_EQ(app_init(), 0);
    set_accel_raw(-8192, 0, 14189);
    run_steps(60);                          /* 300 мс: підсилення встигає оновитись */
    /* 30 * 2.0 = 60 градусів -> 1500 + 60 * 500/90 = 1833 мкс */
    CHECK_NEAR(fake_plat_servo_us, 1833, 5);
}

static void test_button_hold_freezes_servo(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    set_accel_raw(-8192, 0, 14189);
    run_steps(40);
    {
        uint16_t before = fake_plat_servo_us;
        fake_plat_button = 1;               /* натискаємо B1 і тримаємо */
        run_steps(10);                      /* 50 мс > 20 мс антидребезгу -> HOLD */
        fake_plat_button = 0;
        set_accel_raw(0, 0, 16384);         /* плата вирівнялась, але серво заморожене */
        run_steps(40);
        CHECK_EQ(fake_plat_servo_us, before);
    }
}

static void test_led_and_log_run_without_blocking(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    run_steps(250);                         /* 1.25 с */
    CHECK(fake_plat_led_toggles >= 2);
}

static void test_read_error_is_counted_not_fatal(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    set_accel_raw(-8192, 0, 14189);
    run_steps(40);
    CHECK_NEAR(fake_plat_servo_us, 1667, 8); /* крок запису 8 мкс */

    imu.dev_addr = 0x70;
    run_steps(1);
    CHECK_EQ(fake_plat_servo_us, 1500);

    imu.dev_addr = MPU6050_ADDR_AD0_LOW;
    run_steps(1);
    CHECK_NEAR(fake_plat_servo_us, 1667, 8); /* крок запису 8 мкс */
}

/* ---- ЛР3: командний інтерфейс і вимірювання ---- */

static void test_stats_command_prints_all_metrics(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    CHECK(strstr(fake_plat_out, "BOOT fw=host") != NULL);   /* версія в першому рядку */
    run_steps(20);
    fake_plat_out_len = 0;
    fake_plat_rx = "STATS\n";
    run_steps(1);
    CHECK(strstr(fake_plat_out, "STATS begin") != NULL);
    CHECK(strstr(fake_plat_out, "STAT name=imu n=") != NULL);
    CHECK(strstr(fake_plat_out, "JIT name=imu period_us=5000") != NULL);
    CHECK(strstr(fake_plat_out, "MEM stack_used=") != NULL);
    CHECK(strstr(fake_plat_out, "STATS end") != NULL);
}

static void test_period_and_unknown_commands(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    fake_plat_out_len = 0;
    fake_plat_rx = "PERIOD 2\nPERIOD 0\nfoo\nPING\n";
    run_steps(4);                           /* одна команда за прохід циклу */
    CHECK(strstr(fake_plat_out, "OK PERIOD 2") != NULL);
    CHECK(strstr(fake_plat_out, "ERR PERIOD") != NULL);
    CHECK(strstr(fake_plat_out, "ERR unknown") != NULL);
    CHECK(strstr(fake_plat_out, "PONG lat_us=") != NULL);
}

static void test_dump_sends_whole_buffer(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    fake_plat_out_len = 0;
    fake_plat_rx = "DUMP\n";
    run_steps(1);
    CHECK(strstr(fake_plat_out, "DUMP begin n=2000 valid=0") != NULL);
    CHECK(strstr(fake_plat_out, "DUMP end") != NULL);
    /* 2000 значень по 4 цифри, 10 у рядку з комами: 200 рядків по 51 байт */
    CHECK(strstr(fake_plat_out, "name=dump_done") != NULL);
    CHECK(strstr(fake_plat_out, "1500,1500,1500,1500,1500,1500,1500,1500,1500,1500\r\n") != NULL);
}

static void test_record_and_replay_trajectory(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    set_accel_raw(-8192, 0, 14189);
    run_steps(40);                          /* серво ~1667 мкс */
    fake_plat_rx = "REC\n";
    run_steps(1);
    run_steps(40);                          /* 200 мс запису = ~10 значень */
    fake_plat_rx = "STOP\n";
    run_steps(1);
    set_accel_raw(0, 0, 16384);             /* рука повернулась у нуль */
    run_steps(400);                         /* 2 с: фільтр зійшовся до нуля */
    CHECK_NEAR(fake_plat_servo_us, 1500, 10);
    fake_plat_rx = "PLAY\n";
    run_steps(1);
    run_steps(5);                           /* відтворення: серво знову ~1667 */
    CHECK_NEAR(fake_plat_servo_us, 1667, 8); /* крок запису 8 мкс */
}

static void test_motion_mark_latency_measured(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    run_steps(10);
    fake_plat_mark = 1;                     /* сценарій: маркер + зміна нахилу */
    set_accel_raw(-8192, 0, 14189);
    run_steps(40);
    fake_plat_out_len = 0;
    fake_plat_rx = "STATS\n";
    run_steps(1);
    CHECK(strstr(fake_plat_out, "MOTION marks=1 measured=1") != NULL);
}

static void test_button_latency_and_lost_presses(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    fake_plat_presses = 2;                  /* переривання бачило 2 натискання */
    fake_plat_press_pending = 1;
    fake_plat_button = 1;
    run_steps(10);                          /* опитування побачило лише одне */
    fake_plat_button = 0;
    run_steps(10);
    fake_plat_out_len = 0;
    fake_plat_rx = "STATS\n";
    run_steps(1);
    CHECK(strstr(fake_plat_out, "LAT name=btn n=1") != NULL);
    CHECK(strstr(fake_plat_out, "BTN presses=2 toggles=1 lost=1") != NULL);
}

static void test_fault_command_switches_platform(void)
{
    setup();
    CHECK_EQ(app_init(), 0);
    fake_plat_rx = "FAULT 2\n";
    run_steps(1);
    CHECK_EQ(fake_plat_fault, 2);
    fake_plat_rx = "FAULT 0\n";
    run_steps(1);
    CHECK_EQ(fake_plat_fault, 0);
}

int main(void)
{
    RUN(test_selftest_passes_with_healthy_hardware);
    RUN(test_sensor_missing_keeps_servo_neutral);
    RUN(test_tilt_moves_servo_with_gain_one);
    RUN(test_gain_potentiometer_scales_angle);
    RUN(test_button_hold_freezes_servo);
    RUN(test_led_and_log_run_without_blocking);
    RUN(test_read_error_is_counted_not_fatal);
    RUN(test_stats_command_prints_all_metrics);
    RUN(test_period_and_unknown_commands);
    RUN(test_dump_sends_whole_buffer);
    RUN(test_record_and_replay_trajectory);
    RUN(test_motion_mark_latency_measured);
    RUN(test_button_latency_and_lost_presses);
    RUN(test_fault_command_switches_platform);
    return TEST_REPORT();
}
