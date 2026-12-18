#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <math.h>
#include <signal.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#include "../common/protocol.h"
#include "../common/net_utils.h"

/* Khai bao cac ham tu device_sim/device_server.c (bien dich voi -DDEVICE_SERVER_UNIT_TEST) */
void init_device(const char *id, const char *type_str, int port, const char *pass, const char *name);
void update_device_metrics(void);
const char *create_session_token(const char *app_id);
const char *verify_token(const char *token);
void handle_udp_discovery(int udp_fd);
void handle_client_command(int client_fd, char *line);

/* Test hooks trong device_server.c */
int  dev_test_parse_strict_int(const char *str, int *out);
int  dev_test_trigger_shutdown_signal(int sig);
void dev_test_set_log_file(const char *path);
void dev_test_reset_stats(time_t start_ts);
void dev_test_rewind_clock(long delta_sec, int force_day, int force_month, int force_year);
void dev_test_set_session_ts(int idx, time_t ts);
void dev_test_get_state_summary(int *power_on, double *watt, int *timer_active,
                                int *timer_rem, long *day_s, long *month_s,
                                long *year_s, double *energy_wh);

static int g_tests_run = 0;
static int g_tests_failed = 0;

#define ASSERT_TRUE(cond) do { \
    g_tests_run++; \
    if (!(cond)) { \
        fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_tests_failed++; \
    } \
} while (0)

#define ASSERT_EQ_INT(expected, actual) do { \
    int _e = (expected), _a = (actual); \
    g_tests_run++; \
    if (_e != _a) { \
        fprintf(stderr, "  [FAIL] %s:%d: expected %d, got %d (%s)\n", \
                __FILE__, __LINE__, _e, _a, #actual); \
        g_tests_failed++; \
    } \
} while (0)

#define ASSERT_EQ_STR(expected, actual) do { \
    const char *_e = (expected), *_a = (actual); \
    g_tests_run++; \
    if (_a == NULL || strcmp(_e, _a) != 0) { \
        fprintf(stderr, "  [FAIL] %s:%d: expected \"%s\", got \"%s\" (%s)\n", \
                __FILE__, __LINE__, _e, _a ? _a : "(null)", #actual); \
        g_tests_failed++; \
    } \
} while (0)

#define ASSERT_NEAR_DBL(expected, actual, eps) do { \
    double _e = (expected), _a = (actual); \
    g_tests_run++; \
    if (fabs(_e - _a) > (eps)) { \
        fprintf(stderr, "  [FAIL] %s:%d: expected %.4f, got %.4f (%s)\n", \
                __FILE__, __LINE__, _e, _a, #actual); \
        g_tests_failed++; \
    } \
} while (0)

static const char *TEST_LOG = "/tmp/test_device_server_unit.log";

/* Helper: gui 1 lenh vao handle_client_command() qua socketpair va doc phan hoi */
static int run_cmd(const char *cmd, char *resp, size_t resp_size) {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) return -1;

    char line_buf[MAX_LINE_LEN];
    strncpy(line_buf, cmd, sizeof(line_buf) - 1);
    line_buf[sizeof(line_buf) - 1] = '\0';

    handle_client_command(sv[0], line_buf);
    shutdown(sv[0], SHUT_WR);

    int n = recv_line(sv[1], resp, resp_size);
    close(sv[0]);
    close(sv[1]);
    return n;
}

static void setup_device(const char *id, const char *type, int port, const char *pass, const char *name) {
    init_device(id, type, port, pass, name);
    dev_test_set_log_file(TEST_LOG);
    dev_test_reset_stats(time(NULL) - 10);
}

static void test_helpers_and_signals(void) {
    printf("[*] Testing parse_strict_int() & shutdown signal handler...\n");
    int val = 0;

    ASSERT_EQ_INT(1, dev_test_parse_strict_int("0", &val));
    ASSERT_EQ_INT(0, val);
    ASSERT_EQ_INT(1, dev_test_parse_strict_int("8001", &val));
    ASSERT_EQ_INT(8001, val);
    ASSERT_EQ_INT(1, dev_test_parse_strict_int("-42", &val));
    ASSERT_EQ_INT(-42, val);

    ASSERT_EQ_INT(0, dev_test_parse_strict_int(NULL, &val));
    ASSERT_EQ_INT(0, dev_test_parse_strict_int("", &val));
    ASSERT_EQ_INT(0, dev_test_parse_strict_int(" 10", &val));
    ASSERT_EQ_INT(0, dev_test_parse_strict_int("\t10", &val));
    ASSERT_EQ_INT(0, dev_test_parse_strict_int("10", NULL));
    ASSERT_EQ_INT(0, dev_test_parse_strict_int("abc", &val));
    ASSERT_EQ_INT(0, dev_test_parse_strict_int("12x", &val));
    ASSERT_EQ_INT(0, dev_test_parse_strict_int("99999999999999999999999", &val));
    ASSERT_EQ_INT(0, dev_test_parse_strict_int("3000000000", &val));

    ASSERT_EQ_INT(0, dev_test_trigger_shutdown_signal(SIGTERM));
}

static void test_init_and_sessions_lru(void) {
    printf("[*] Testing init_device(), sessions & LRU eviction (256 slots)...\n");

    /* Khoi tao ten mac dinh (name == NULL va name == "") */
    setup_device("L01", "LIGHT", 8001, "123456", NULL);
    char resp[MAX_LINE_LEN];
    ASSERT_TRUE(run_cmd("AUTH|APP1|123456", resp, sizeof(resp)) > 0);
    ASSERT_TRUE(strstr(resp, "|LIGHT_L01|") != NULL);

    setup_device("L02", "LIGHT", 8001, "123456", "");
    ASSERT_TRUE(run_cmd("AUTH|APP1|123456", resp, sizeof(resp)) > 0);
    ASSERT_TRUE(strstr(resp, "|LIGHT_L02|") != NULL);

    /* verify_token bien */
    ASSERT_TRUE(verify_token(NULL) == NULL);
    ASSERT_TRUE(verify_token("") == NULL);
    ASSERT_TRUE(verify_token("NON_EXISTENT_TOK") == NULL);

    /* Cap nhat lai token cho cung App ID */
    setup_device("L03", "LIGHT", 8001, "123456", "Den_Test");
    char tok1[TOKEN_LEN], tok2[TOKEN_LEN];
    const char *t1 = create_session_token("APP_SAME");
    ASSERT_TRUE(t1 != NULL && strlen(t1) == 16);
    strncpy(tok1, t1, sizeof(tok1));
    ASSERT_EQ_STR("APP_SAME", verify_token(tok1));

    const char *t2 = create_session_token("APP_SAME");
    ASSERT_TRUE(t2 != NULL && strlen(t2) == 16);
    strncpy(tok2, t2, sizeof(tok2));
    ASSERT_EQ_STR("APP_SAME", verify_token(tok2));

    /* Lap day 256 session va kiem tra LRU thu hoi dung phien cu nhat (slot 42) */
    setup_device("L04", "LIGHT", 8001, "123456", "Den_LRU");
    char evicted_tok[TOKEN_LEN] = {0};
    char kept_tok[TOKEN_LEN] = {0};

    for (int i = 0; i < 256; i++) {
        char app_name[32];
        snprintf(app_name, sizeof(app_name), "APP_%03d", i);
        const char *tk = create_session_token(app_name);
        ASSERT_TRUE(tk != NULL);
        dev_test_set_session_ts(i, 10000 + i);
        if (i == 42) strncpy(evicted_tok, tk, sizeof(evicted_tok) - 1);
        if (i == 100) strncpy(kept_tok, tk, sizeof(kept_tok) - 1);
    }
    /* Dat slot 42 la nhan roi lau nhat (timestamp nho nhat = 100) */
    dev_test_set_session_ts(42, 100);

    const char *new_tk = create_session_token("APP_OVERFLOW");
    ASSERT_TRUE(new_tk != NULL);
    ASSERT_EQ_STR("APP_OVERFLOW", verify_token(new_tk));
    ASSERT_TRUE(verify_token(evicted_tok) == NULL); /* Slot 42 phai bi thu hoi */
    ASSERT_EQ_STR("APP_100", verify_token(kept_tok));
}

static void test_metrics_rollover_and_timer(void) {
    printf("[*] Testing update_device_metrics() (energy, day/month/year rollover & timer)...\n");
    setup_device("L10", "LIGHT", 8001, "123456", "Den_Metrics");

    /* elapsed <= 0 -> khong thay doi gi */
    dev_test_rewind_clock(0, -1, -1, -1);
    update_device_metrics();

    char resp[MAX_LINE_LEN];
    ASSERT_TRUE(run_cmd("AUTH|APP1|123456", resp, sizeof(resp)) > 0);
    char tok[TOKEN_LEN];
    char *p1 = strchr(resp, '|');
    char *p2 = strchr(p1 + 1, '|');
    char *p3 = strchr(p2 + 1, '|');
    size_t tlen = (size_t)(p3 - (p2 + 1));
    memcpy(tok, p2 + 1, tlen);
    tok[tlen] = '\0';

    char cmd[256];
    snprintf(cmd, sizeof(cmd), "SET_POWER|%s|ON", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|POWER_OK|ON|40.0", resp);

    /* Tua nguoc 3600s -> 40W * 1h = 40.0 Wh */
    dev_test_rewind_clock(3600, -1, -1, -1);
    update_device_metrics();
    int pwr = 0, t_act = 0, t_rem = 0;
    long d_s = 0, m_s = 0, y_s = 0;
    double w = 0.0, wh = 0.0;
    dev_test_get_state_summary(&pwr, &w, &t_act, &t_rem, &d_s, &m_s, &y_s, &wh);
    ASSERT_EQ_INT(1, pwr);
    ASSERT_EQ_INT(3600, (int)d_s);
    ASSERT_EQ_INT(3600, (int)m_s);
    ASSERT_EQ_INT(3600, (int)y_s);
    ASSERT_NEAR_DBL(40.0, wh, 0.01);

    /* Sang ngay moi -> reset day_seconds, giu month/year */
    dev_test_rewind_clock(60, 99, -1, -1);
    update_device_metrics();
    dev_test_get_state_summary(&pwr, &w, &t_act, &t_rem, &d_s, &m_s, &y_s, &wh);
    ASSERT_EQ_INT(60, (int)d_s);
    ASSERT_EQ_INT(3660, (int)m_s);
    ASSERT_EQ_INT(3660, (int)y_s);

    /* Sang thang moi -> reset day & month, giu year */
    dev_test_rewind_clock(30, -1, 99, -1);
    update_device_metrics();
    dev_test_get_state_summary(&pwr, &w, &t_act, &t_rem, &d_s, &m_s, &y_s, &wh);
    ASSERT_EQ_INT(30, (int)d_s);
    ASSERT_EQ_INT(30, (int)m_s);
    ASSERT_EQ_INT(3690, (int)y_s);

    /* Sang nam moi -> reset ca 3 bo dem */
    dev_test_rewind_clock(10, -1, -1, 0);
    update_device_metrics();
    dev_test_get_state_summary(&pwr, &w, &t_act, &t_rem, &d_s, &m_s, &y_s, &wh);
    ASSERT_EQ_INT(10, (int)d_s);
    ASSERT_EQ_INT(10, (int)m_s);
    ASSERT_EQ_INT(10, (int)y_s);

    /* Hen gio: dat 20s OFF, chua het han sau 5s, kich hoat OFF sau 20s */
    snprintf(cmd, sizeof(cmd), "SET_TIMER|%s|20|OFF", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|TIMER_OK|20|OFF", resp);

    dev_test_rewind_clock(5, -1, -1, -1);
    update_device_metrics();
    dev_test_get_state_summary(&pwr, &w, &t_act, &t_rem, &d_s, &m_s, &y_s, &wh);
    ASSERT_EQ_INT(1, t_act);
    ASSERT_EQ_INT(15, t_rem);
    ASSERT_EQ_INT(1, pwr);

    /* Kiem tra GET_INFO khi timer dang active */
    snprintf(cmd, sizeof(cmd), "GET_INFO|%s", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_TRUE(strstr(resp, "|15|OFF|") != NULL);

    dev_test_rewind_clock(20, -1, -1, -1);
    update_device_metrics();
    dev_test_get_state_summary(&pwr, &w, &t_act, &t_rem, &d_s, &m_s, &y_s, &wh);
    ASSERT_EQ_INT(0, t_act);
    ASSERT_EQ_INT(0, t_rem);
    ASSERT_EQ_INT(0, pwr);
    ASSERT_NEAR_DBL(0.0, w, 0.001);

    /* Hen gio kich hoat ON */
    snprintf(cmd, sizeof(cmd), "SET_TIMER|%s|10|ON", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    snprintf(cmd, sizeof(cmd), "GET_INFO|%s", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_TRUE(strstr(resp, "|10|ON|") != NULL);

    dev_test_rewind_clock(12, -1, -1, -1);
    update_device_metrics();
    dev_test_get_state_summary(&pwr, &w, &t_act, &t_rem, &d_s, &m_s, &y_s, &wh);
    ASSERT_EQ_INT(1, pwr);
    ASSERT_NEAR_DBL(40.0, w, 0.001);
}

static void test_udp_discovery(void) {
    printf("[*] Testing handle_udp_discovery()...\n");
    setup_device("UDP01", "AC", 8003, "123456", "Dieu_Hoa_UDP");

    /* fd khong hop le -> thoat an toan */
    handle_udp_discovery(-1);

    int srv_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int cli_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ASSERT_TRUE(srv_fd >= 0 && cli_fd >= 0);

    struct sockaddr_in srv_addr;
    memset(&srv_addr, 0, sizeof(srv_addr));
    srv_addr.sin_family      = AF_INET;
    srv_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    srv_addr.sin_port        = htons(0); /* Ephemeral port */
    ASSERT_EQ_INT(0, bind(srv_fd, (struct sockaddr *)&srv_addr, sizeof(srv_addr)));

    socklen_t slen = sizeof(srv_addr);
    ASSERT_EQ_INT(0, getsockname(srv_fd, (struct sockaddr *)&srv_addr, &slen));

    struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
    setsockopt(cli_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    /* 1. Goi SCAN_REQ hop le -> nhan SCAN_RES dung format */
    const char *req = "SCAN_REQ\r\n";
    ASSERT_TRUE(sendto(cli_fd, req, strlen(req), 0,
                       (struct sockaddr *)&srv_addr, sizeof(srv_addr)) > 0);
    handle_udp_discovery(srv_fd);

    char buf[256];
    ssize_t n = recvfrom(cli_fd, buf, sizeof(buf) - 1, 0, NULL, NULL);
    ASSERT_TRUE(n > 0);
    buf[n] = '\0';
    ASSERT_EQ_STR("SCAN_RES|UDP01|AC|8003|Dieu_Hoa_UDP\r\n", buf);

    /* 2. Goi tin khong phai SCAN_REQ -> bo qua */
    const char *noise = "RANDOM_MSG\r\n";
    ASSERT_TRUE(sendto(cli_fd, noise, strlen(noise), 0,
                       (struct sockaddr *)&srv_addr, sizeof(srv_addr)) > 0);
    handle_udp_discovery(srv_fd);

    close(cli_fd);
    close(srv_fd);
}

static void test_all_tcp_commands(void) {
    printf("[*] Testing all TCP commands (LIGHT, FAN, AC, AUTH, PASSWD, TIMER, METRICS)...\n");
    char resp[MAX_LINE_LEN];
    char cmd[256];

    /* --- 1. LIGHT device --- */
    setup_device("LIGHT01", "LIGHT", 8001, "123456", "Den_PK");

    /* Dong rong -> khong gui gi */
    ASSERT_EQ_INT(0, run_cmd("", resp, sizeof(resp)));

    /* PING */
    ASSERT_TRUE(run_cmd("PING", resp, sizeof(resp)) > 0);
    ASSERT_TRUE(strncmp(resp, "100|PONG|LIGHT01|", 17) == 0);

    /* AUTH loi & thanh cong */
    ASSERT_TRUE(run_cmd("AUTH|APP1", resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);
    ASSERT_TRUE(run_cmd("AUTH|THIS_APP_ID_IS_WAY_TOO_LONG_OVER_32_CHARS|123456", resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);
    ASSERT_TRUE(run_cmd("AUTH|APP1|wrong", resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("201|WRONG_PASSWORD", resp);

    ASSERT_TRUE(run_cmd("AUTH|APP1|123456", resp, sizeof(resp)) > 0);
    ASSERT_TRUE(strncmp(resp, "100|AUTH_OK|", 12) == 0);

    const char *tok = create_session_token("APP1");
    ASSERT_TRUE(tok != NULL);

    /* UNAUTHORIZED */
    ASSERT_TRUE(run_cmd("GET_INFO|BADTOKEN", resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("203|UNAUTHORIZED", resp);
    ASSERT_TRUE(run_cmd("GET_INFO", resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("203|UNAUTHORIZED", resp);

    /* PASSWD */
    snprintf(cmd, sizeof(cmd), "PASSWD|%s|123456", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);

    snprintf(cmd, sizeof(cmd), "PASSWD|%s|wrong_old|newpass", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("202|WRONG_OLD_PASSWORD", resp);

    snprintf(cmd, sizeof(cmd), "PASSWD|%s|123456|newpass99", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|PASSWD_OK", resp);

    ASSERT_TRUE(run_cmd("AUTH|APP1|newpass99", resp, sizeof(resp)) > 0);
    ASSERT_TRUE(strncmp(resp, "100|AUTH_OK|", 12) == 0);
    tok = create_session_token("APP1");

    /* SET_POWER */
    snprintf(cmd, sizeof(cmd), "SET_POWER|%s|INVALID", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);

    snprintf(cmd, sizeof(cmd), "SET_POWER|%s|ON", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|POWER_OK|ON|40.0", resp);

    snprintf(cmd, sizeof(cmd), "SET_POWER|%s|OFF", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|POWER_OK|OFF|0.0", resp);

    /* SET_TIMER */
    snprintf(cmd, sizeof(cmd), "SET_TIMER|%s|abc|ON", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);

    snprintf(cmd, sizeof(cmd), "SET_TIMER|%s|-5|ON", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);

    snprintf(cmd, sizeof(cmd), "SET_TIMER|%s|60|ON", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|TIMER_OK|60|ON", resp);

    snprintf(cmd, sizeof(cmd), "SET_TIMER|%s|0|OFF", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|TIMER_CANCELLED", resp);

    /* SET_FAN & SET_AC tren LIGHT phai bao 204 */
    snprintf(cmd, sizeof(cmd), "SET_FAN|%s|2", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);

    snprintf(cmd, sizeof(cmd), "SET_AC|%s|COOL|24", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);

    /* GET_INFO & GET_METRICS & UNKNOWN_CMD */
    snprintf(cmd, sizeof(cmd), "GET_INFO|%s", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_TRUE(strncmp(resp, "100|INFO|LIGHT01|LIGHT|Den_PK|OFF|0.0|", 38) == 0);
    ASSERT_TRUE(strstr(resp, "|0|NONE|") != NULL);

    snprintf(cmd, sizeof(cmd), "GET_METRICS|%s", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_TRUE(strncmp(resp, "100|METRICS|", 12) == 0);

    snprintf(cmd, sizeof(cmd), "NO_SUCH_CMD|%s", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("205|UNKNOWN_CMD", resp);

    /* --- 2. FAN device --- */
    setup_device("FAN01", "FAN", 8002, "123456", "Quat_PN");
    tok = create_session_token("APP_FAN");

    snprintf(cmd, sizeof(cmd), "SET_POWER|%s|ON", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|POWER_OK|ON|30.0", resp);

    snprintf(cmd, sizeof(cmd), "SET_FAN|%s|0", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);

    snprintf(cmd, sizeof(cmd), "SET_FAN|%s|4", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);

    snprintf(cmd, sizeof(cmd), "SET_FAN|%s|2", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|FAN_OK|2|50.0", resp);

    snprintf(cmd, sizeof(cmd), "SET_FAN|%s|3", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|FAN_OK|3|75.0", resp);

    /* --- 3. AC device --- */
    setup_device("AC01", "AC", 8003, "123456", "Dieu_Hoa_PK");
    tok = create_session_token("APP_AC");

    snprintf(cmd, sizeof(cmd), "SET_POWER|%s|ON", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);

    snprintf(cmd, sizeof(cmd), "SET_AC|%s|AUTO|24", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);

    snprintf(cmd, sizeof(cmd), "SET_AC|%s|COOL|17", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);

    snprintf(cmd, sizeof(cmd), "SET_AC|%s|COOL|31", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("204|INVALID_PARAM", resp);

    snprintf(cmd, sizeof(cmd), "SET_AC|%s|COOL|20", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|AC_OK|COOL|20|1500.0", resp);

    snprintf(cmd, sizeof(cmd), "SET_AC|%s|HEAT|28", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|AC_OK|HEAT|28|1500.0", resp);

    snprintf(cmd, sizeof(cmd), "SET_AC|%s|DRY|25", tok);
    ASSERT_TRUE(run_cmd(cmd, resp, sizeof(resp)) > 0);
    ASSERT_EQ_STR("100|AC_OK|DRY|25|600.0", resp);
}

int main(void) {
    printf("=== UNIT TEST: device_sim/device_server.c ===\n");
    if (chdir("/tmp") != 0) {
        perror("chdir(/tmp)");
        return 1;
    }
    remove(TEST_LOG);

    test_helpers_and_signals();
    test_init_and_sessions_lru();
    test_metrics_rollover_and_timer();
    test_udp_discovery();
    test_all_tcp_commands();

    remove(TEST_LOG);
    remove("/tmp/device_L01.log");
    remove("/tmp/device_L02.log");
    remove("/tmp/device_L03.log");
    remove("/tmp/device_L04.log");
    remove("/tmp/device_L10.log");
    remove("/tmp/device_UDP01.log");
    remove("/tmp/device_LIGHT01.log");
    remove("/tmp/device_FAN01.log");
    remove("/tmp/device_AC01.log");

    printf("\n=== KET QUA: %d assertions, %d failed ===\n", g_tests_run, g_tests_failed);
    return (g_tests_failed == 0) ? 0 : 1;
}
