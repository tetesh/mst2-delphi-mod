#include "boot_gate.h"

static int equal(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static const char *spaces(const char *p) {
    while (*p == ' ' || *p == '\t') ++p;
    return p;
}
void boot_snapshot_init(struct boot_snapshot *s, unsigned self, unsigned parent,
                        unsigned child, const char *mode) {
    *s = (struct boot_snapshot){0};
    s->self = self; s->parent = parent; s->child = child; s->mode = mode;
    if (self < 2 || parent < 2 || child < 2 || self == parent ||
        self == child || parent == child) s->bad = 1;
}
int boot_snapshot_line(struct boot_snapshot *s, const char *line) {
    char text[1024], name[96];
    unsigned n = 0, pid = 0;
    if (!s || s->bad || !line) return 0;
    while (line[n] && n < sizeof text - 1) { text[n] = line[n]; ++n; }
    if (line[n]) goto denied;
    while (n && (text[n-1] == '\n' || text[n-1] == '\r' || text[n-1] == ' ' || text[n-1] == '\t')) --n;
    text[n] = 0;
    const char *p = spaces(text);
    if (!s->header) {
        if (!equal(p, "pid Arguments")) goto denied;
        s->header = 1; return 1;
    }
    if (++s->rows > 128 || *p < '0' || *p > '9') goto denied;
    while (*p >= '0' && *p <= '9') {
        if (pid > 214748364u || (pid == 214748364u && *p > '7')) goto denied;
        pid = pid * 10 + (unsigned)(*p++ - '0');
    }
    if (!pid || (*p != ' ' && *p != '\t')) goto denied;
    p = spaces(p);
    const char *base = p, *end = p;
    while (*end && *end != ' ' && *end != '\t') {
        if (*end == '/') base = end + 1;
        ++end;
    }
    n = (unsigned)(end - base);
    if (!n || n >= sizeof name) goto denied;
    for (unsigned j = 0; j < n; ++j) name[j] = base[j];
    name[n] = 0;
    p = spaces(end);
    if (pid == s->self) {
        if (!equal(name, "navsd-cold-early") || !equal(p, s->mode) || s->seen_self++) goto denied;
        return 1;
    }
    if (pid == s->parent) {
        if (!equal(name, "ksh") || !equal(p, "-o ignoreeof /ffs/etc/rc") || s->seen_parent++) goto denied;
        return 1;
    }
    if (pid == s->child) {
        if (!equal(name, "pidin") || !equal(p, "ar") || s->counts[15]++) goto denied;
        return 1;
    }
    if (pid == 1) {
        if (!equal(name, "procnto-smp-instr") || s->seen_kernel++) goto denied;
        return 1;
    }
    static const struct { const char *name, *args; } allowed[] = {
        {"RTCTimeSync", "-c5"},
        {"devc-seromap", "-T56 -O 262144 -opriority=26 -e -F -b115200 -u3 -c48000000/16 0x48020000^2,106"},
        {"slogger", ""}, {"pipe", ""}, {"resource_seed", "dma=0,31"},
        {"devf-generic", "-r -x1 edma=8,clk=64000000,dc=0"},
        {"devb-sd", "cam pnp,bounce=64k disk name=mmc blk noatime,cache=512K,commit=high qnx6 snapshot=0 sd d=sddriver_j6:if=2,name=emmc"},
        {"TimeStampDriver", ""}, {"SlogPrinter", ""},
        {"tracelogger", "-s 15 -w -f /tmp/startup_MIB.kev"}, {"ksh", ""},
        {"on", "-p 15 ksh -o ignoreeof /ffs/etc/rc"}
    };
    for (unsigned j = 0; j < sizeof allowed / sizeof allowed[0]; ++j)
        if (equal(name, allowed[j].name) && equal(p, allowed[j].args)) {
            if (s->counts[j]++) goto denied;
            return 1;
        }
denied:
    s->bad = 1; return 0;
}
int boot_snapshot_ok(const struct boot_snapshot *s) {
    return s && !s->bad && s->header && s->seen_self == 1 &&
           s->seen_parent == 1 && s->seen_kernel == 1 && s->counts[15] == 1;
}
