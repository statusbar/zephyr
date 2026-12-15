/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* The Linux end of the eth_loop bench, run on the Raspberry Pi 5 the board
 * is cabled to. It changes nothing on the Pi: it opens a packet socket,
 * joins one multicast group for as long as it runs, and reads the hardware
 * stamps the Pi's PHC gives (for the test stream, the Pi's receive filter
 * must stamp every frame: hwstamp_ctl -r 1, put back after).
 *
 *   eth_loop_pi_test tx <if> <seconds>
 *       sends the test stream to 91:E0:F0:00:FE:01, 8000 frames a second
 *   eth_loop_pi_test rx <if> <seconds> <board MAC>
 *       takes the board's test stream (91:E0:F0:00:FE:02): frames, losses by
 *       the 32-bit count, the gap between receive stamps, and each frame's
 *       arrival against the time it names (AVTP time less 2 ms)
 *   eth_loop_pi_test gptp <if> <seconds> <board MAC>
 *       the board's clock against this one, the soak report's way: the
 *       board's Pdelay_Resp_Follow_Up time less this end's receive stamp of
 *       the Pdelay_Resp
 *
 * Build: cc -O2 -o eth_loop_pi_test eth_loop_pi_test.c
 */

#define _GNU_SOURCE
#include <errno.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <linux/errqueue.h>
#include <linux/if_packet.h>
#include <linux/net_tstamp.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

#define FRAME_OCTETS 408
#define PERIOD_NS 125000LL
#define NS 1000000000LL

static uint8_t const PI_TO_BOARD[6] = {0x91, 0xE0, 0xF0, 0x00, 0xFE, 0x01};
static uint8_t const BOARD_TO_PI[6] = {0x91, 0xE0, 0xF0, 0x00, 0xFE, 0x02};

/* The AVTP part of a test frame, after the Ethernet header (and tag). */
struct __attribute__((packed)) avtp_test
{
    uint8_t subtype;
    uint8_t flags;
    uint8_t sequence;
    uint8_t tu;
    uint8_t stream_id[8];
    uint32_t avtp_timestamp;
    uint32_t format;
    uint16_t stream_data_length;
    uint16_t format_specific;
    uint32_t count;
};

static int64_t now_ns(clockid_t c)
{
    struct timespec t;

    clock_gettime(c, &t);
    return (int64_t)t.tv_sec * NS + t.tv_nsec;
}

static int open_socket(char const* ifname, int* ifindex, uint8_t mac[6])
{
    int fd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    struct ifreq ifr;

    if (fd < 0) {
        perror("socket");
        exit(1);
    }
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
    if (ioctl(fd, SIOCGIFINDEX, &ifr) < 0 || (*ifindex = ifr.ifr_ifindex, ioctl(fd, SIOCGIFHWADDR, &ifr) < 0)) {
        perror("ioctl");
        exit(1);
    }
    memcpy(mac, ifr.ifr_hwaddr.sa_data, 6);
    struct sockaddr_ll sll = {.sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_ALL), .sll_ifindex = *ifindex};
    if (bind(fd, (struct sockaddr*)&sll, sizeof(sll)) < 0) {
        perror("bind");
        exit(1);
    }
    return fd;
}

static void join(int fd, int ifindex, uint8_t const group[6])
{
    struct packet_mreq mr = {.mr_ifindex = ifindex, .mr_type = PACKET_MR_MULTICAST, .mr_alen = 6};

    memcpy(mr.mr_address, group, 6);
    if (setsockopt(fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &mr, sizeof(mr)) < 0) {
        perror("PACKET_ADD_MEMBERSHIP");
        exit(1);
    }
}

static void stamp_receive(int fd)
{
    int flags =
        SOF_TIMESTAMPING_RX_HARDWARE | SOF_TIMESTAMPING_RAW_HARDWARE | SOF_TIMESTAMPING_RX_SOFTWARE | SOF_TIMESTAMPING_SOFTWARE;

    if (setsockopt(fd, SOL_SOCKET, SO_TIMESTAMPING, &flags, sizeof(flags)) < 0) {
        perror("SO_TIMESTAMPING");
        exit(1);
    }
}

static void realtime_on_cpu1(void)
{
    cpu_set_t set;
    struct sched_param p = {.sched_priority = 40};

    CPU_ZERO(&set);
    CPU_SET(1, &set);
    if (sched_setaffinity(0, sizeof(set), &set) < 0 || sched_setscheduler(0, SCHED_FIFO, &p) < 0) {
        perror("realtime");
    }
}

/* ------------------------------------------------------------ tx */

static int run_tx(char const* ifname, int seconds)
{
    int ifindex;
    uint8_t mac[6];
    int fd = open_socket(ifname, &ifindex, mac);
    uint8_t frame[FRAME_OCTETS];
    struct sockaddr_ll to = {.sll_family = AF_PACKET, .sll_ifindex = ifindex, .sll_halen = 6};
    struct avtp_test* a = (struct avtp_test*)(frame + 18);
    uint32_t frames = (uint32_t)seconds * 8000U, refused = 0;

    memcpy(to.sll_addr, PI_TO_BOARD, 6);
    memset(frame, 0, sizeof(frame));
    memcpy(frame, PI_TO_BOARD, 6);
    memcpy(frame + 6, mac, 6);
    *(uint16_t*)(frame + 12) = htons(0x8100);
    *(uint16_t*)(frame + 14) = htons((3 << 13) | 2);
    *(uint16_t*)(frame + 16) = htons(0x22F0);
    a->subtype = 0x02;
    a->flags = 0x81;
    memcpy(a->stream_id, mac, 6);
    realtime_on_cpu1();
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (uint32_t i = 0; i < frames; i++) {
        next.tv_nsec += PERIOD_NS;
        if (next.tv_nsec >= NS) {
            next.tv_nsec -= NS;
            next.tv_sec++;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        a->sequence = (uint8_t)i;
        a->count = htonl(i);
        if (sendto(fd, frame, sizeof(frame), 0, (struct sockaddr*)&to, sizeof(to)) != (ssize_t)sizeof(frame)) {
            refused++;
        }
    }
    printf("tx: sent %u frames, %u refused by the socket\n", frames - refused, refused);
    return 0;
}

/* ------------------------------------------------------------ rx */

struct spread
{
    int64_t* v;
    size_t n, cap;
};

static void add(struct spread* s, int64_t x)
{
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 1 << 16;
        s->v = realloc(s->v, s->cap * sizeof(*s->v));
    }
    s->v[s->n++] = x;
}

static int cmp64(void const* a, void const* b)
{
    int64_t x = *(int64_t const*)a, y = *(int64_t const*)b;

    return (x > y) - (x < y);
}

static void print_spread(char const* what, struct spread* s)
{
    if (s->n == 0) {
        printf("%s: none\n", what);
        return;
    }
    qsort(s->v, s->n, sizeof(*s->v), cmp64);
    printf(
        "%s: min %lld / median %lld / max %lld ns over %zu; 1%% %lld, 99%% %lld\n",
        what,
        (long long)s->v[0],
        (long long)s->v[s->n / 2],
        (long long)s->v[s->n - 1],
        s->n,
        (long long)s->v[s->n / 100],
        (long long)s->v[(s->n * 99) / 100]);
}

/* A frame and its hardware receive stamp (0 when there is none). */
static ssize_t receive(int fd, uint8_t* buf, size_t len, int64_t* hw)
{
    char control[512];
    struct iovec iov = {.iov_base = buf, .iov_len = len};
    struct msghdr msg = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof(control)};
    ssize_t got = recvmsg(fd, &msg, 0);

    *hw = 0;
    for (struct cmsghdr* c = CMSG_FIRSTHDR(&msg); got > 0 && c != NULL; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SO_TIMESTAMPING) {
            struct timespec* ts = (struct timespec*)CMSG_DATA(c);

            *hw = (int64_t)ts[2].tv_sec * NS + ts[2].tv_nsec;
        }
    }
    return got;
}

static int parse_mac(char const* text, uint8_t mac[6])
{
    unsigned int b[6];

    if (sscanf(text, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) {
        return -1;
    }
    for (int i = 0; i < 6; i++) {
        mac[i] = (uint8_t)b[i];
    }
    return 0;
}

/* The offset of the AVTP part, tagged or with the tag taken off by the NIC. */
static int avtp_offset(uint8_t const* f, ssize_t got)
{
    if (got >= 18 + (ssize_t)sizeof(struct avtp_test) && ntohs(*(uint16_t const*)(f + 12)) == 0x8100 &&
        ntohs(*(uint16_t const*)(f + 16)) == 0x22F0) {
        return 18;
    }
    if (got >= 14 + (ssize_t)sizeof(struct avtp_test) && ntohs(*(uint16_t const*)(f + 12)) == 0x22F0) {
        return 14;
    }
    return -1;
}

static int run_rx(char const* ifname, int seconds, char const* board)
{
    int ifindex;
    uint8_t mac[6], from[6], f[2048];
    int fd = open_socket(ifname, &ifindex, mac);
    struct spread gaps = {0}, arrival = {0};
    uint32_t frames = 0, lost = 0, backwards = 0, no_stamp = 0, expected = 0, first = 0, last = 0;
    int64_t last_hw = 0, end = now_ns(CLOCK_MONOTONIC) + (int64_t)seconds * NS;

    if (parse_mac(board, from) != 0) {
        return 2;
    }
    join(fd, ifindex, BOARD_TO_PI);
    stamp_receive(fd);
    while (now_ns(CLOCK_MONOTONIC) < end) {
        int64_t hw;
        ssize_t got = receive(fd, f, sizeof(f), &hw);
        int off = got > 0 ? avtp_offset(f, got) : -1;

        if (off < 0 || memcmp(f, BOARD_TO_PI, 6) != 0 || memcmp(f + 6, from, 6) != 0) {
            continue;
        }
        const struct avtp_test* a = (const struct avtp_test*)(f + off);
        uint32_t count = ntohl(a->count);

        if (frames == 0) {
            first = count;
        } else if (count > expected) {
            lost += count - expected;
        } else if (count < expected) {
            backwards++;
        }
        expected = count + 1;
        last = count;
        frames++;
        if (hw == 0) {
            no_stamp++;
            last_hw = 0;
            continue;
        }
        if (last_hw != 0) {
            add(&gaps, hw - last_hw);
        }
        last_hw = hw;
        /* The time the frame names, on the board's clock: its AVTP time less
		 * the 2 ms the board adds, against when it reached this end.
		 */
        uint32_t due = ntohl(a->avtp_timestamp) - 2000000U;
        add(&arrival, (int64_t)(int32_t)((uint32_t)hw - due));
    }
    printf("rx: frames %u lost %u backwards %u no-stamp %u, counts %u..%u\n", frames, lost, backwards, no_stamp, first, last);
    print_spread("stamp gap", &gaps);
    print_spread("arrival less due (this clock less the board's, plus the wire)", &arrival);
    return 0;
}

/* ------------------------------------------------------------ gptp */

static int64_t ptp_time(uint8_t const* t)
{
    uint64_t s = 0;

    for (int i = 0; i < 6; i++) {
        s = (s << 8) | t[i];
    }
    return (int64_t)s * NS + ntohl(*(uint32_t const*)(t + 6));
}

static int run_gptp(char const* ifname, int seconds, char const* board)
{
    int ifindex;
    uint8_t mac[6], from[6], f[2048];
    int fd = open_socket(ifname, &ifindex, mac);
    struct spread offsets = {0};
    int64_t resp_rx[65536] = {0};
    int64_t end = now_ns(CLOCK_MONOTONIC) + (int64_t)seconds * NS;

    if (parse_mac(board, from) != 0) {
        return 2;
    }
    stamp_receive(fd);
    while (now_ns(CLOCK_MONOTONIC) < end) {
        int64_t hw;
        ssize_t got = receive(fd, f, sizeof(f), &hw);

        if (got < 14 + 54 || ntohs(*(uint16_t const*)(f + 12)) != 0x88F7 || memcmp(f + 6, from, 6) != 0) {
            continue;
        }
        uint8_t const* p = f + 14;
        uint16_t seq = ntohs(*(uint16_t const*)(p + 30));

        if ((p[0] & 0x0F) == 0x3) {
            resp_rx[seq] = hw;
        } else if ((p[0] & 0x0F) == 0xA && resp_rx[seq] != 0) {
            add(&offsets, ptp_time(p + 34) - resp_rx[seq]);
            resp_rx[seq] = 0;
        }
    }
    print_spread("board's Pdelay_Resp send time less this end's receive stamp", &offsets);
    return 0;
}

int main(int argc, char** argv)
{
    if (argc >= 4 && strcmp(argv[1], "tx") == 0) {
        return run_tx(argv[2], atoi(argv[3]));
    }
    if (argc >= 5 && strcmp(argv[1], "rx") == 0) {
        return run_rx(argv[2], atoi(argv[3]), argv[4]);
    }
    if (argc >= 5 && strcmp(argv[1], "gptp") == 0) {
        return run_gptp(argv[2], atoi(argv[3]), argv[4]);
    }
    fprintf(stderr, "usage: %s tx <if> <seconds> | rx <if> <seconds> <board MAC> | gptp <if> <seconds> <board MAC>\n", argv[0]);
    return 2;
}
