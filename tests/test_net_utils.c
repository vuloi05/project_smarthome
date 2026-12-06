#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../common/net_utils.h"
#include "../common/protocol.h"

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

#define ASSERT_EQ_DOUBLE(expected, actual) do { \
    double _e = (expected), _a = (actual); \
    g_tests_run++; \
    if (fabs(_e - _a) > 1e-6) { \
        fprintf(stderr, "  [FAIL] %s:%d: expected %.4f, got %.4f (%s)\n", \
                __FILE__, __LINE__, _e, _a, #actual); \
        g_tests_failed++; \
    } \
} while (0)

static void test_device_type_and_ac_mode_conversions(void) {
    printf("[*] Testing device_type & ac_mode conversions...\n");

    ASSERT_EQ_STR("LIGHT", device_type_to_str(DEV_LIGHT));
    ASSERT_EQ_STR("FAN", device_type_to_str(DEV_FAN));
    ASSERT_EQ_STR("AC", device_type_to_str(DEV_AC));
    ASSERT_EQ_STR("UNKNOWN", device_type_to_str((DeviceType)99));

    ASSERT_EQ_INT(DEV_LIGHT, str_to_device_type("LIGHT"));
    ASSERT_EQ_INT(DEV_LIGHT, str_to_device_type("light"));
    ASSERT_EQ_INT(DEV_FAN, str_to_device_type("FAN"));
    ASSERT_EQ_INT(DEV_FAN, str_to_device_type("Fan"));
    ASSERT_EQ_INT(DEV_AC, str_to_device_type("AC"));
    ASSERT_EQ_INT(DEV_AC, str_to_device_type("ac"));
    ASSERT_EQ_INT(DEV_LIGHT, str_to_device_type("INVALID_TYPE"));

    ASSERT_EQ_STR("COOL", ac_mode_to_str(AC_MODE_COOL));
    ASSERT_EQ_STR("HEAT", ac_mode_to_str(AC_MODE_HEAT));
    ASSERT_EQ_STR("DRY", ac_mode_to_str(AC_MODE_DRY));
    ASSERT_EQ_STR("COOL", ac_mode_to_str((ACMode)99));

    ASSERT_EQ_INT(AC_MODE_COOL, str_to_ac_mode("COOL"));
    ASSERT_EQ_INT(AC_MODE_COOL, str_to_ac_mode("cool"));
    ASSERT_EQ_INT(AC_MODE_HEAT, str_to_ac_mode("HEAT"));
    ASSERT_EQ_INT(AC_MODE_HEAT, str_to_ac_mode("Heat"));
    ASSERT_EQ_INT(AC_MODE_DRY, str_to_ac_mode("DRY"));
    ASSERT_EQ_INT(AC_MODE_DRY, str_to_ac_mode("dry"));
    ASSERT_EQ_INT(AC_MODE_COOL, str_to_ac_mode("UNKNOWN_MODE"));
}

static void test_calculate_watt(void) {
    printf("[*] Testing calculate_watt()...\n");

    /* Khi tat thiet bi, cong suat luon bang 0 */
    ASSERT_EQ_DOUBLE(0.0, calculate_watt(DEV_LIGHT, 0, 1, AC_MODE_COOL, 20));
    ASSERT_EQ_DOUBLE(0.0, calculate_watt(DEV_FAN, 0, 3, AC_MODE_COOL, 20));
    ASSERT_EQ_DOUBLE(0.0, calculate_watt(DEV_AC, 0, 1, AC_MODE_HEAT, 30));

    /* Bong den */
    ASSERT_EQ_DOUBLE(WATT_LIGHT_ON, calculate_watt(DEV_LIGHT, 1, 1, AC_MODE_COOL, 24));

    /* Quat dien */
    ASSERT_EQ_DOUBLE(WATT_FAN_SPEED_1, calculate_watt(DEV_FAN, 1, 1, AC_MODE_COOL, 24));
    ASSERT_EQ_DOUBLE(WATT_FAN_SPEED_2, calculate_watt(DEV_FAN, 1, 2, AC_MODE_COOL, 24));
    ASSERT_EQ_DOUBLE(WATT_FAN_SPEED_3, calculate_watt(DEV_FAN, 1, 3, AC_MODE_COOL, 24));
    ASSERT_EQ_DOUBLE(WATT_FAN_SPEED_1, calculate_watt(DEV_FAN, 1, 0, AC_MODE_COOL, 24));
    ASSERT_EQ_DOUBLE(WATT_FAN_SPEED_1, calculate_watt(DEV_FAN, 1, 9, AC_MODE_COOL, 24));

    /* Dieu hoa */
    ASSERT_EQ_DOUBLE(WATT_AC_DRY, calculate_watt(DEV_AC, 1, 1, AC_MODE_DRY, 22));
    ASSERT_EQ_DOUBLE(1600.0, calculate_watt(DEV_AC, 1, 1, AC_MODE_COOL, 18));
    ASSERT_EQ_DOUBLE(1200.0, calculate_watt(DEV_AC, 1, 1, AC_MODE_COOL, 26));
    ASSERT_EQ_DOUBLE(1000.0, calculate_watt(DEV_AC, 1, 1, AC_MODE_COOL, 30));
    ASSERT_EQ_DOUBLE(1000.0, calculate_watt(DEV_AC, 1, 1, AC_MODE_COOL, 35)); /* clamp diff < 0 */

    ASSERT_EQ_DOUBLE(1000.0, calculate_watt(DEV_AC, 1, 1, AC_MODE_HEAT, 18));
    ASSERT_EQ_DOUBLE(1600.0, calculate_watt(DEV_AC, 1, 1, AC_MODE_HEAT, 30));
    ASSERT_EQ_DOUBLE(1000.0, calculate_watt(DEV_AC, 1, 1, AC_MODE_HEAT, 15)); /* clamp diff < 0 */

    ASSERT_EQ_DOUBLE(WATT_AC_BASE, calculate_watt(DEV_AC, 1, 1, (ACMode)99, 25));
    ASSERT_EQ_DOUBLE(0.0, calculate_watt((DeviceType)99, 1, 1, AC_MODE_COOL, 25));
}

static void test_validation_helpers(void) {
    printf("[*] Testing validation helpers...\n");

    ASSERT_EQ_INT(0, is_valid_power_state(NULL));
    ASSERT_EQ_INT(0, is_valid_power_state(""));
    ASSERT_EQ_INT(0, is_valid_power_state("TOGGLE"));
    ASSERT_EQ_INT(1, is_valid_power_state("ON"));
    ASSERT_EQ_INT(1, is_valid_power_state("off"));
    ASSERT_EQ_INT(1, is_valid_power_state("On"));

    ASSERT_EQ_INT(0, is_valid_fan_speed(0));
    ASSERT_EQ_INT(1, is_valid_fan_speed(1));
    ASSERT_EQ_INT(1, is_valid_fan_speed(2));
    ASSERT_EQ_INT(1, is_valid_fan_speed(3));
    ASSERT_EQ_INT(0, is_valid_fan_speed(4));
    ASSERT_EQ_INT(0, is_valid_fan_speed(-1));

    ASSERT_EQ_INT(0, is_valid_ac_mode_str(NULL));
    ASSERT_EQ_INT(0, is_valid_ac_mode_str("AUTO"));
    ASSERT_EQ_INT(1, is_valid_ac_mode_str("COOL"));
    ASSERT_EQ_INT(1, is_valid_ac_mode_str("heat"));
    ASSERT_EQ_INT(1, is_valid_ac_mode_str("Dry"));

    ASSERT_EQ_INT(0, is_valid_ac_temp(17));
    ASSERT_EQ_INT(1, is_valid_ac_temp(18));
    ASSERT_EQ_INT(1, is_valid_ac_temp(24));
    ASSERT_EQ_INT(1, is_valid_ac_temp(30));
    ASSERT_EQ_INT(0, is_valid_ac_temp(31));

    ASSERT_EQ_INT(0, is_valid_timer_seconds(-1));
    ASSERT_EQ_INT(1, is_valid_timer_seconds(0));
    ASSERT_EQ_INT(1, is_valid_timer_seconds(3600));
    ASSERT_EQ_INT(1, is_valid_timer_seconds(86400));
    ASSERT_EQ_INT(0, is_valid_timer_seconds(86401));

    ASSERT_EQ_INT(0, is_valid_identifier(NULL, 10));
    ASSERT_EQ_INT(0, is_valid_identifier("", 10));
    ASSERT_EQ_INT(1, is_valid_identifier("OK_123", 10));
    ASSERT_EQ_INT(1, is_valid_identifier("12345", 6));   /* len == max_len - 1 */
    ASSERT_EQ_INT(0, is_valid_identifier("123456", 6));  /* len == max_len */
    ASSERT_EQ_INT(0, is_valid_identifier("a|b", 10));
    ASSERT_EQ_INT(0, is_valid_identifier("a\rb", 10));
    ASSERT_EQ_INT(0, is_valid_identifier("a\nb", 10));
}

static void check_hex_string(const char *s, size_t expected_len) {
    ASSERT_EQ_INT((int)expected_len, (int)strlen(s));
    for (size_t i = 0; i < expected_len; i++) {
        int ok = isdigit((unsigned char)s[i]) || (s[i] >= 'A' && s[i] <= 'F');
        ASSERT_TRUE(ok);
    }
}

static void test_generate_random_hex(void) {
    printf("[*] Testing generate_random_hex()...\n");

    char h8[16], h16a[32], h16b[32], h32[64];
    generate_random_hex(h8, 8);
    check_hex_string(h8, 8);

    generate_random_hex(h16a, 16);
    check_hex_string(h16a, 16);

    generate_random_hex(h16b, 16);
    check_hex_string(h16b, 16);
    ASSERT_TRUE(strcmp(h16a, h16b) != 0);

    generate_random_hex(h32, 32);
    check_hex_string(h32, 32);
}

static void test_send_and_recv_line(void) {
    printf("[*] Testing send_line() & recv_line() over socketpair...\n");

    int sv[2];
    ASSERT_EQ_INT(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    char buf[64];

    /* Edge cases: max_len == 0 va fd khong hop le */
    ASSERT_EQ_INT(-1, recv_line(sv[1], buf, 0));
    ASSERT_EQ_INT(-1, recv_line(-1, buf, sizeof(buf)));
    ASSERT_EQ_INT(-1, send_line(-1, "TEST"));

    /* send_line voi chuoi thuong, ket thuc '\n', va ket thuc "\r\n" */
    ASSERT_EQ_INT(0, send_line(sv[0], "PLAIN_LINE"));
    ASSERT_EQ_INT(0, send_line(sv[0], "LF_LINE\n"));
    ASSERT_EQ_INT(0, send_line(sv[0], "CRLF_LINE\r\n"));

    ASSERT_EQ_INT(10, recv_line(sv[1], buf, sizeof(buf)));
    ASSERT_EQ_STR("PLAIN_LINE", buf);

    ASSERT_EQ_INT(7, recv_line(sv[1], buf, sizeof(buf)));
    ASSERT_EQ_STR("LF_LINE", buf);

    ASSERT_EQ_INT(9, recv_line(sv[1], buf, sizeof(buf)));
    ASSERT_EQ_STR("CRLF_LINE", buf);

    /* Kiem tra cat bot theo max_len */
    ASSERT_EQ_INT(0, send_line(sv[0], "ABCDEFGHIJ"));
    ASSERT_EQ_INT(5, recv_line(sv[1], buf, 6));
    ASSERT_EQ_STR("ABCDE", buf);
    ASSERT_EQ_INT(5, recv_line(sv[1], buf, sizeof(buf)));
    ASSERT_EQ_STR("FGHIJ", buf);

    /* Nhan du lieu chi co '\n' va du lieu chua co '\n' truoc khi peer dong ket noi */
    const char *raw = "ONLY_LF\nPARTIAL_EOF";
    ASSERT_TRUE(send(sv[0], raw, strlen(raw), 0) == (ssize_t)strlen(raw));
    close(sv[0]);

    ASSERT_EQ_INT(7, recv_line(sv[1], buf, sizeof(buf)));
    ASSERT_EQ_STR("ONLY_LF", buf);

    ASSERT_EQ_INT(11, recv_line(sv[1], buf, sizeof(buf)));
    ASSERT_EQ_STR("PARTIAL_EOF", buf);

    /* EOF sau khi da doc het du lieu -> tra ve 0 */
    ASSERT_EQ_INT(0, recv_line(sv[1], buf, sizeof(buf)));
    close(sv[1]);
}

static void test_write_log_functions(void) {
    printf("[*] Testing write_log() & write_log_level()...\n");

    const char *log_path = "/tmp/test_net_utils.log";
    remove(log_path);

    write_log(NULL, "Stdout only message %d", 1);
    write_log(log_path, "Plain log entry %d", 42);
    write_log_level(log_path, LOG_LEVEL_WARN, "Warning test %s", "abc");
    write_log_level(log_path, NULL, "Null level fallback");
    write_log_level(log_path, "", "Empty level fallback");

    FILE *fp = fopen(log_path, "r");
    ASSERT_TRUE(fp != NULL);
    if (fp != NULL) {
        char content[2048];
        size_t rd = fread(content, 1, sizeof(content) - 1, fp);
        content[rd] = '\0';
        fclose(fp);

        ASSERT_TRUE(strstr(content, "Plain log entry 42") != NULL);
        ASSERT_TRUE(strstr(content, "[WARN] Warning test abc") != NULL);
        ASSERT_TRUE(strstr(content, "[INFO] Null level fallback") != NULL);
        ASSERT_TRUE(strstr(content, "[INFO] Empty level fallback") != NULL);
    }

    remove(log_path);
}

int main(void) {
    printf("=== UNIT TEST: common/net_utils.c ===\n");

    test_device_type_and_ac_mode_conversions();
    test_calculate_watt();
    test_validation_helpers();
    test_generate_random_hex();
    test_send_and_recv_line();
    test_write_log_functions();

    printf("\n=== KET QUA: %d assertions, %d failed ===\n",
           g_tests_run, g_tests_failed);
    return (g_tests_failed == 0) ? 0 : 1;
}
