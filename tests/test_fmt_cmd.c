/* ЛР3: тести форматування (заміна printf), розбору команд, статистики і буфера траєкторії. */
#include "test_framework.h"
#include <string.h>
#include "fmt.h"
#include "cmd.h"
#include "metrics.h"
#include "traj.h"

static char buf[128];

static void test_fmt_integers_and_padding(void)
{
    fmt_snprintf(buf, sizeof buf, "a=%d b=%u c=%ld d=%lu", -42, 7u, -100000L, 4000000000UL);
    CHECK(strcmp(buf, "a=-42 b=7 c=-100000 d=4000000000") == 0);
    fmt_snprintf(buf, sizeof buf, "%02X %02lX %x %5u|%05d", 0x5, 0x20UL, 0xbeefu, 42u, -12);
    CHECK(strcmp(buf, "05 20 beef    42|-0012") == 0);
    fmt_snprintf(buf, sizeof buf, "%s=%c %% %s", "mode", 'H', "LIVE");
    CHECK(strcmp(buf, "mode=H % LIVE") == 0);
}

static void test_fmt_matches_log_format(void)
{
    /* рядок самотесту з ЛР2 має виглядати так само, як з printf */
    int n = fmt_snprintf(buf, sizeof buf, "[SELFTEST] mpu6050 who_am_i=0x%02X i2c_err=0x%02lX ", 0x68, 0x20UL);
    CHECK(strcmp(buf, "[SELFTEST] mpu6050 who_am_i=0x68 i2c_err=0x20 ") == 0);
    CHECK_EQ(n, (int)strlen(buf));
}

static void test_fmt_truncates_safely(void)
{
    char small[8];
    int n = fmt_snprintf(small, sizeof small, "%s", "0123456789");
    CHECK(strcmp(small, "0123456") == 0);
    CHECK_EQ(n, 7);
    fmt_snprintf(buf, sizeof buf, "%d", 0);
    CHECK(strcmp(buf, "0") == 0);
}

static int feed_str(cmd_line_t *l, const char *s)
{
    int done = 0;
    while (*s) {
        done = cmd_feed(l, *s++);
    }
    return done;
}

static void test_cmd_line_assembly(void)
{
    cmd_line_t l;
    cmd_line_init(&l);
    CHECK_EQ(feed_str(&l, "stats\r"), 0);
    CHECK_EQ(cmd_feed(&l, '\n'), 1);
    CHECK(strcmp(l.buf, "STATS") == 0);
    CHECK_EQ(feed_str(&l, "\n"), 0); /* порожній рядок - не команда */
    /* задовгий рядок відкидається, наступний розбирається нормально */
    CHECK_EQ(feed_str(&l, "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX\n"), 0);
    CHECK_EQ(feed_str(&l, "PING\n"), 1);
    CHECK(strcmp(l.buf, "PING") == 0);
}

static void test_cmd_parse(void)
{
    cmd_t c = cmd_parse("PERIOD 3");
    CHECK_EQ(c.id, CMD_PERIOD);
    CHECK_EQ(c.has_arg, 1);
    CHECK_EQ(c.arg, 3);
    c = cmd_parse("DUMP");
    CHECK_EQ(c.id, CMD_DUMP);
    CHECK_EQ(c.has_arg, 0);
    c = cmd_parse("FAULT   2");
    CHECK_EQ(c.id, CMD_FAULT);
    CHECK_EQ(c.arg, 2);
    c = cmd_parse("BURN -5");
    CHECK_EQ(c.arg, -5);
    CHECK_EQ(cmd_parse("STATSX").id, CMD_UNKNOWN);  /* префікс не рахується */
    CHECK_EQ(cmd_parse("HELLO").id, CMD_UNKNOWN);
    CHECK_EQ(cmd_parse("   ").id, CMD_NONE);
    CHECK_EQ(cmd_parse("STOP").id, CMD_STOP);
}

static void test_perf_stat(void)
{
    perf_stat_t s = { .name = "x" };
    perf_reset(&s);
    perf_add(&s, 480, 48);   /* 10 мкс */
    perf_add(&s, 4800, 48);  /* 100 мкс */
    perf_add(&s, 960, 48);   /* 20 мкс */
    CHECK_EQ(s.n, 3);
    CHECK_EQ(s.min_cyc, 480);
    CHECK_EQ(s.max_cyc, 4800);
    CHECK_EQ(perf_avg_us(&s), 43);
}

static void test_jitter(void)
{
    jitter_t j;
    int i;
    jitter_reset(&j);
    for (i = 0; i < 99; i++) {
        jitter_add(&j, 5010, 5000);    /* +10 мкс */
    }
    jitter_add(&j, 17000, 5000);       /* блокування 17 мс: пропущено 2 запуски */
    CHECK_EQ(j.n, 100);
    CHECK_EQ(j.min_us, 10);
    CHECK_EQ(j.max_us, 12000);
    CHECK_EQ(j.missed, 2);
    CHECK_EQ(j.hist[0], 99);
    CHECK_EQ(j.hist[JIT_BINS - 1], 1);
    CHECK_EQ(jitter_p99_le_us(&j), 50);
    jitter_add(&j, 4000, 5000);        /* ранній запуск: -1000 мкс */
    CHECK_EQ(j.min_us, -1000);
}

static traj_t t;

static void test_traj_record_and_play(void)
{
    uint16_t us;
    int i;
    traj_init(&t);
    CHECK_EQ(traj_get(&t, 0), TRAJ_FILL_US);
    CHECK_EQ(traj_play_start(&t), 0);  /* нічого не записано */
    traj_rec_start(&t);
    CHECK_EQ(traj_rec_push(&t, 1604), 1);
    CHECK_EQ(traj_rec_push(&t, 1700), 1);
    traj_stop(&t);
    CHECK_EQ(traj_rec_push(&t, 1800), 0); /* після STOP запис не йде */
    CHECK_EQ(traj_play_start(&t), 1);
    CHECK_EQ(traj_play_next(&t, &us), 1);
    CHECK_EQ(us, 1604);
    CHECK_EQ(traj_play_next(&t, &us), 1);
    CHECK_EQ(us, 1700);
    CHECK_EQ(traj_play_next(&t, &us), 0);
    CHECK_EQ(t.mode, TRAJ_IDLE);
    traj_rec_start(&t);
    for (i = 0; i < (int)TRAJ_CAP - 1; i++) {
        traj_rec_push(&t, 1500);
    }
    CHECK_EQ(traj_rec_push(&t, 1500), 0); /* буфер заповнено */
    CHECK_EQ(t.count, TRAJ_CAP);
}

int main(void)
{
    RUN(test_fmt_integers_and_padding);
    RUN(test_fmt_matches_log_format);
    RUN(test_fmt_truncates_safely);
    RUN(test_cmd_line_assembly);
    RUN(test_cmd_parse);
    RUN(test_perf_stat);
    RUN(test_jitter);
    RUN(test_traj_record_and_play);
    return TEST_REPORT();
}
