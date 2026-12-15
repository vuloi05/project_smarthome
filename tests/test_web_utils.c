#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>

#include "web_utils.h"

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

static void test_url_decode(void) {
    printf("[*] Testing url_decode()...\n");
    char out[64];

    url_decode(out, "Den+Phong+Khach", sizeof(out));
    ASSERT_EQ_STR("Den Phong Khach", out);

    url_decode(out, "SET_POWER%7CON%20100%25", sizeof(out));
    ASSERT_EQ_STR("SET_POWER|ON 100%", out);

    /* Ky tu % khong phai hex giu nguyen */
    url_decode(out, "100%ZZ", sizeof(out));
    ASSERT_EQ_STR("100%ZZ", out);

    /* Cat ngan an toan khi bo dem nho */
    char small[5];
    url_decode(small, "ABCDEFGH", sizeof(small));
    ASSERT_EQ_STR("ABCD", small);

    /* Tham so bien / NULL */
    url_decode(out, NULL, sizeof(out));
    ASSERT_EQ_STR("", out);
    url_decode(NULL, "abc", 10);
    url_decode(out, "abc", 0);
}

static void test_get_query_param(void) {
    printf("[*] Testing get_query_param()...\n");
    char out[64];
    const char *q = "room_id=2&id=LIGHT01&name=Den+Ban%201&empty=";

    ASSERT_EQ_INT(1, get_query_param(q, "id", out, sizeof(out)));
    ASSERT_EQ_STR("LIGHT01", out);

    ASSERT_EQ_INT(1, get_query_param(q, "room_id", out, sizeof(out)));
    ASSERT_EQ_STR("2", out);

    ASSERT_EQ_INT(1, get_query_param(q, "name", out, sizeof(out)));
    ASSERT_EQ_STR("Den Ban 1", out);

    ASSERT_EQ_INT(1, get_query_param(q, "empty", out, sizeof(out)));
    ASSERT_EQ_STR("", out);

    /* Khong trung tien to sai & khoa khong ton tai */
    ASSERT_EQ_INT(0, get_query_param(q, "room", out, sizeof(out)));
    ASSERT_EQ_STR("", out);
    ASSERT_EQ_INT(0, get_query_param(q, "missing", out, sizeof(out)));

    /* NULL / rong */
    ASSERT_EQ_INT(0, get_query_param(NULL, "id", out, sizeof(out)));
    ASSERT_EQ_INT(0, get_query_param(q, NULL, out, sizeof(out)));
    ASSERT_EQ_INT(0, get_query_param(q, "", out, sizeof(out)));
    ASSERT_EQ_INT(0, get_query_param(q, "id", NULL, sizeof(out)));
    ASSERT_EQ_INT(0, get_query_param(q, "id", out, 0));
}

static void test_json_escape(void) {
    printf("[*] Testing json_escape()...\n");
    char out[64];

    json_escape("Normal text 123", out, sizeof(out));
    ASSERT_EQ_STR("Normal text 123", out);

    json_escape("He said \"Hi\"\\path\n\r\t\x01ok", out, sizeof(out));
    ASSERT_EQ_STR("He said \\\"Hi\\\"\\\\path\\n\\r\\tok", out);

    /* Cat ngan ngay ranh gioi escape (khong ghi nua ky tu '\') */
    char tiny[3];
    json_escape("a\"", tiny, sizeof(tiny));
    ASSERT_EQ_STR("a", tiny);

    char tiny_n[3];
    json_escape("a\n", tiny_n, sizeof(tiny_n));
    ASSERT_EQ_STR("a", tiny_n);

    char tiny_r[3];
    json_escape("a\r", tiny_r, sizeof(tiny_r));
    ASSERT_EQ_STR("a", tiny_r);

    char tiny_t[3];
    json_escape("a\t", tiny_t, sizeof(tiny_t));
    ASSERT_EQ_STR("a", tiny_t);

    json_escape(NULL, out, sizeof(out));
    ASSERT_EQ_STR("", out);
    json_escape("abc", NULL, 10);
    json_escape("abc", out, 0);
}

static void test_parse_web_port(void) {
    printf("[*] Testing parse_web_port()...\n");
    int port = -1;

    ASSERT_EQ_INT(1, parse_web_port("8080", &port));
    ASSERT_EQ_INT(8080, port);
    ASSERT_EQ_INT(1, parse_web_port("1", &port));
    ASSERT_EQ_INT(1, port);
    ASSERT_EQ_INT(1, parse_web_port("65535", &port));
    ASSERT_EQ_INT(65535, port);

    ASSERT_EQ_INT(0, parse_web_port("0", &port));
    ASSERT_EQ_INT(0, parse_web_port("-80", &port));
    ASSERT_EQ_INT(0, parse_web_port("65536", &port));
    ASSERT_EQ_INT(0, parse_web_port("8080abc", &port));
    ASSERT_EQ_INT(0, parse_web_port("+8080", &port));
    ASSERT_EQ_INT(0, parse_web_port(" 8080", &port));
    ASSERT_EQ_INT(0, parse_web_port("", &port));
    ASSERT_EQ_INT(0, parse_web_port(NULL, &port));
    ASSERT_EQ_INT(0, parse_web_port("8080", NULL));
}

static void test_parse_http_request_line(void) {
    printf("[*] Testing parse_http_request_line()...\n");
    char method[16], path[64], query[128];

    ASSERT_EQ_INT(1, parse_http_request_line(
        "GET /api/device/cmd?dev_id=LIGHT01&cmd=SET_POWER%7CON HTTP/1.1\r\nHost: localhost\r\n",
        method, sizeof(method), path, sizeof(path), query, sizeof(query)));
    ASSERT_EQ_STR("GET", method);
    ASSERT_EQ_STR("/api/device/cmd", path);
    ASSERT_EQ_STR("dev_id=LIGHT01&cmd=SET_POWER%7CON", query);

    ASSERT_EQ_INT(1, parse_http_request_line(
        "GET / HTTP/1.1\r\n",
        method, sizeof(method), path, sizeof(path), query, sizeof(query)));
    ASSERT_EQ_STR("GET", method);
    ASSERT_EQ_STR("/", path);
    ASSERT_EQ_STR("", query);

    ASSERT_EQ_INT(0, parse_http_request_line("INVALID_ONLY_ONE_TOKEN",
        method, sizeof(method), path, sizeof(path), query, sizeof(query)));
    ASSERT_EQ_INT(0, parse_http_request_line(NULL,
        method, sizeof(method), path, sizeof(path), query, sizeof(query)));
    ASSERT_EQ_INT(0, parse_http_request_line("GET / HTTP/1.1",
        method, 0, path, sizeof(path), query, sizeof(query)));
}

static void test_build_device_command_with_token(void) {
    printf("[*] Testing build_device_command_with_token()...\n");
    char out[128];

    ASSERT_EQ_INT(1, build_device_command_with_token("SET_POWER|ON", "ABCD1234", out, sizeof(out)));
    ASSERT_EQ_STR("SET_POWER|ABCD1234|ON", out);

    ASSERT_EQ_INT(1, build_device_command_with_token("SET_AC|COOL|24", "TOK99", out, sizeof(out)));
    ASSERT_EQ_STR("SET_AC|TOK99|COOL|24", out);

    /* Cac truong hop loi / tiem lenh */
    ASSERT_EQ_INT(0, build_device_command_with_token("NO_BAR", "TOK", out, sizeof(out)));
    ASSERT_EQ_INT(0, build_device_command_with_token("|ON", "TOK", out, sizeof(out)));
    ASSERT_EQ_INT(0, build_device_command_with_token("SET_POWER|", "TOK", out, sizeof(out)));
    ASSERT_EQ_INT(0, build_device_command_with_token("SET_POWER|ON\r\nPING", "TOK", out, sizeof(out)));
    ASSERT_EQ_INT(0, build_device_command_with_token("SET_POWER|ON", "BAD|TOK", out, sizeof(out)));
    ASSERT_EQ_INT(0, build_device_command_with_token("SET_POWER|ON", "", out, sizeof(out)));
    ASSERT_EQ_INT(0, build_device_command_with_token("", "TOK", out, sizeof(out)));
    ASSERT_EQ_INT(0, build_device_command_with_token(NULL, "TOK", out, sizeof(out)));

    char tiny[8];
    ASSERT_EQ_INT(0, build_device_command_with_token("SET_POWER|ON", "TOKEN123456", tiny, sizeof(tiny)));
    ASSERT_EQ_STR("", tiny);
}

static void test_safe_append_str(void) {
    printf("[*] Testing safe_append_str()...\n");
    char buf[10];
    size_t off = 0;

    safe_append_str(buf, sizeof(buf), &off, "Hello");
    ASSERT_EQ_STR("Hello", buf);
    ASSERT_EQ_INT(5, (int)off);

    safe_append_str(buf, sizeof(buf), &off, " World!");
    ASSERT_EQ_STR("Hello Wor", buf);
    ASSERT_EQ_INT(9, (int)off);

    /* Goi tiep khi bo dem da day -> khong tran */
    safe_append_str(buf, sizeof(buf), &off, "More");
    ASSERT_EQ_STR("Hello Wor", buf);
    ASSERT_EQ_INT(9, (int)off);

    safe_append_str(NULL, 10, &off, "x");
    safe_append_str(buf, 0, &off, "x");
}

static void test_send_http_response(void) {
    printf("[*] Testing send_all_bytes() & send_http_response() over socketpair...\n");
    int sv[2];
    ASSERT_EQ_INT(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    ASSERT_EQ_INT(0, send_http_response(sv[0], "application/json", "{\"ok\":true}"));
    shutdown(sv[0], SHUT_WR);

    char recv_buf[512];
    size_t total = 0;
    ssize_t n;
    while ((n = recv(sv[1], recv_buf + total, sizeof(recv_buf) - 1 - total, 0)) > 0) {
        total += (size_t)n;
    }
    recv_buf[total] = '\0';

    ASSERT_TRUE(strstr(recv_buf, "HTTP/1.1 200 OK\r\n") == recv_buf);
    ASSERT_TRUE(strstr(recv_buf, "Content-Type: application/json; charset=utf-8\r\n") != NULL);
    ASSERT_TRUE(strstr(recv_buf, "Content-Length: 11\r\n") != NULL);
    ASSERT_TRUE(strstr(recv_buf, "\r\n\r\n{\"ok\":true}") != NULL);

    close(sv[0]);
    close(sv[1]);

    /* Loi voi fd dong / tham so khong hop le */
    ASSERT_EQ_INT(-1, send_all_bytes(-1, "abc", 3));
    ASSERT_EQ_INT(-1, send_all_bytes(1, NULL, 3));
    ASSERT_EQ_INT(0, send_all_bytes(1, NULL, 0));
    ASSERT_EQ_INT(-1, send_http_response(-1, "text/plain", "hi"));
    ASSERT_EQ_INT(-1, send_http_response(1, NULL, "hi"));
    ASSERT_EQ_INT(-1, send_http_response(1, "text/plain", NULL));

    /* Gui vao socket da dong dau doc -> tra -1 ma khong bi SIGPIPE */
    int sv2[2];
    ASSERT_EQ_INT(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sv2));
    close(sv2[1]);
    ASSERT_EQ_INT(-1, send_http_response(sv2[0], "text/plain", "hello"));
    close(sv2[0]);
}

int main(void) {
    printf("=== UNIT TEST: client_app/web_utils.c ===\n");
    test_url_decode();
    test_get_query_param();
    test_json_escape();
    test_parse_web_port();
    test_parse_http_request_line();
    test_build_device_command_with_token();
    test_safe_append_str();
    test_send_http_response();

    printf("\n=== KET QUA: %d assertions, %d failed ===\n", g_tests_run, g_tests_failed);
    return (g_tests_failed == 0) ? 0 : 1;
}
