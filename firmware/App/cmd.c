#include "cmd.h"

void cmd_line_init(cmd_line_t *l)
{
    l->len = 0;
    l->too_long = 0;
    l->buf[0] = '\0';
}

int cmd_feed(cmd_line_t *l, char c)
{
    if (c == '\r') {
        return 0;
    }
    if (c == '\n') {
        int ok = !l->too_long && l->len > 0U;
        l->buf[l->len] = '\0';
        l->len = 0;
        l->too_long = 0;
        return ok;
    }
    if (l->len + 1U >= CMD_LINE_MAX) {
        l->too_long = 1;
        return 0;
    }
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    }
    l->buf[l->len++] = c;
    return 0;
}

static const struct {
    const char *name;
    cmd_id_t    id;
} k_cmds[] = {
    { "STATS", CMD_STATS }, { "RESET", CMD_RESET }, { "VER", CMD_VER },
    { "MEM", CMD_MEM },     { "LOG", CMD_LOG },     { "PERIOD", CMD_PERIOD },
    { "BURN", CMD_BURN },   { "FAULT", CMD_FAULT }, { "REC", CMD_REC },
    { "PLAY", CMD_PLAY },   { "STOP", CMD_STOP },   { "DUMP", CMD_DUMP },
    { "PING", CMD_PING },   { "HELP", CMD_HELP },
    { "TASKS", CMD_TASKS }, { "STACK", CMD_STACK }, { "HEAP", CMD_HEAP },
    { "HOLD", CMD_HOLD },   { "HOG", CMD_HOG },     { "LOCK", CMD_LOCK },
    { "STARVE", CMD_STARVE }, { "QFLOOD", CMD_QFLOOD }, { "ALLOC", CMD_ALLOC },
    { "OVF", CMD_OVF },     { "CSW", CMD_CSW },     { "QSTAT", CMD_QSTAT },
};

cmd_t cmd_parse(const char *line)
{
    cmd_t c;
    unsigned i;

    c.id = CMD_NONE;
    c.has_arg = 0;
    c.arg = 0;
    while (*line == ' ') {
        line++;
    }
    if (*line == '\0') {
        return c;
    }
    c.id = CMD_UNKNOWN;
    for (i = 0; i < sizeof k_cmds / sizeof k_cmds[0]; i++) {
        const char *a = line;
        const char *b = k_cmds[i].name;
        while (*b != '\0' && *a == *b) {
            a++;
            b++;
        }
        if (*b == '\0' && (*a == '\0' || *a == ' ')) {
            int neg = 0;
            c.id = k_cmds[i].id;
            while (*a == ' ') {
                a++;
            }
            if (*a == '-') {
                neg = 1;
                a++;
            }
            while (*a >= '0' && *a <= '9') {
                c.has_arg = 1;
                c.arg = c.arg * 10 + (*a - '0');
                a++;
            }
            if (neg) {
                c.arg = -c.arg;
            }
            break;
        }
    }
    return c;
}
