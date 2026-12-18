#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <poll.h>
#include <signal.h>
#include <limits.h>

#include "../common/protocol.h"
#include "../common/net_utils.h"

#define MAX_CLIENTS   256
#define MAX_SESSIONS  256

static volatile sig_atomic_t g_running = 1;

static void handle_shutdown_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static int parse_strict_int(const char *str, int *out) {
    if (str == NULL || *str == '\0' || *str == ' ' || *str == '\t' || out == NULL) return 0;
    char *endptr = NULL;
    errno = 0;
    long val = strtol(str, &endptr, 10);
    if (errno != 0 || endptr == str || *endptr != '\0') return 0;
    if (val < INT_MIN || val > INT_MAX) return 0;
    *out = (int)val;
    return 1;
}

/* Thống kê đo lường tải và hiệu năng phục vụ của server */
typedef struct {
    long   total_connections;
    long   active_connections;
    long   peak_connections;
    long   total_requests;
    long   rejected_connections;
    time_t start_time;
} ServerLoadStats;

static ServerLoadStats g_stats;

/* Cấu trúc lưu phiên xác thực: gắn Token với App ID và thời điểm hoạt động gần nhất (LRU eviction) */
typedef struct {
    int    active;
    char   app_id[ID_LEN];
    char   token[TOKEN_LEN];
    time_t last_active_ts;
} AuthSession;

/* Cấu trúc trạng thái của Thiết bị điện */
typedef struct {
    char       id[ID_LEN];
    DeviceType type;
    char       name[NAME_LEN];
    int        tcp_port;
    char       password[PASS_LEN];
    char       log_file[128];

    /* Trạng thái hoạt động hiện tại */
    int        power_on;          /* 0 = OFF, 1 = ON */
    int        fan_speed;         /* 1, 2, 3 (dành cho Quạt) */
    ACMode     ac_mode;           /* COOL, HEAT, DRY (dành cho Điều hòa) */
    int        ac_temp;           /* 18 .. 30 độ C (dành cho Điều hòa) */
    double     current_watt;      /* Công suất tiêu thụ tức thời (W) */

    /* Hẹn giờ bật/tắt */
    int        timer_active;      /* 0 = Không hẹn giờ, 1 = Đang hẹn giờ */
    int        timer_remaining;   /* Số giây còn lại */
    int        timer_target_on;   /* Trạng thái đích khi hết giờ: 1 = ON, 0 = OFF */

    /* Thống kê thời gian hoạt động (giây) và điện năng (Wh) */
    long       day_seconds;
    long       month_seconds;
    long       year_seconds;
    double     total_energy_wh;

    /* Mốc thời gian cập nhật gần nhất */
    time_t     last_update_ts;
    int        last_day;
    int        last_month;
    int        last_year;

    /* Danh sách các ứng dụng đã xác thực */
    AuthSession sessions[MAX_SESSIONS];
} DeviceState;

static DeviceState g_dev;

/* Khởi tạo thông số ban đầu cho thiết bị */
void init_device(const char *id, const char *type_str, int port, const char *pass, const char *name) {
    memset(&g_dev, 0, sizeof(g_dev));
    strncpy(g_dev.id, id, sizeof(g_dev.id) - 1);
    g_dev.type = str_to_device_type(type_str);
    g_dev.tcp_port = port;
    strncpy(g_dev.password, pass, sizeof(g_dev.password) - 1);

    if (name != NULL && strlen(name) > 0) {
        strncpy(g_dev.name, name, sizeof(g_dev.name) - 1);
    } else {
        snprintf(g_dev.name, sizeof(g_dev.name), "%s_%s", device_type_to_str(g_dev.type), g_dev.id);
    }

    snprintf(g_dev.log_file, sizeof(g_dev.log_file), "device_%s.log", g_dev.id);

    /* Thông số mặc định khi khởi động */
    g_dev.power_on      = 0;
    g_dev.fan_speed     = 1;
    g_dev.ac_mode       = AC_MODE_COOL;
    g_dev.ac_temp       = 26;
    g_dev.current_watt  = 0.0;
    g_dev.timer_active  = 0;

    time_t now = time(NULL);
    struct tm *tm_now = localtime(&now);
    g_dev.last_update_ts = now;
    g_dev.last_day       = tm_now->tm_mday;
    g_dev.last_month     = tm_now->tm_mon;
    g_dev.last_year      = tm_now->tm_year;

    write_log(g_dev.log_file, "Khoi tao thiet bi ID=%s, Loai=%s, Ten=%s, TCP_Port=%d",
              g_dev.id, device_type_to_str(g_dev.type), g_dev.name, g_dev.tcp_port);
}

/* Cập nhật thời gian hoạt động (ngày/tháng/năm), điện năng tiêu thụ và bộ đếm hẹn giờ */
void update_device_metrics(void) {
    time_t now = time(NULL);
    long elapsed = (long)(now - g_dev.last_update_ts);
    if (elapsed <= 0) return;

    struct tm *tm_now = localtime(&now);

    /* Kiểm tra sang ngày / tháng / năm mới */
    if (tm_now->tm_year != g_dev.last_year) {
        g_dev.year_seconds  = 0;
        g_dev.month_seconds = 0;
        g_dev.day_seconds   = 0;
        g_dev.last_year     = tm_now->tm_year;
        g_dev.last_month    = tm_now->tm_mon;
        g_dev.last_day      = tm_now->tm_mday;
    } else if (tm_now->tm_mon != g_dev.last_month) {
        g_dev.month_seconds = 0;
        g_dev.day_seconds   = 0;
        g_dev.last_month    = tm_now->tm_mon;
        g_dev.last_day      = tm_now->tm_mday;
    } else if (tm_now->tm_mday != g_dev.last_day) {
        g_dev.day_seconds   = 0;
        g_dev.last_day      = tm_now->tm_mday;
    }

    /* Nếu thiết bị đang BẬT, cộng dồn thời gian và điện năng tiêu thụ (E = P * t) */
    if (g_dev.power_on) {
        g_dev.day_seconds   += elapsed;
        g_dev.month_seconds += elapsed;
        g_dev.year_seconds  += elapsed;
        g_dev.total_energy_wh += g_dev.current_watt * ((double)elapsed / 3600.0);
    }

    /* Xử lý bộ đếm hẹn giờ (Timer) */
    if (g_dev.timer_active) {
        g_dev.timer_remaining -= (int)elapsed;
        if (g_dev.timer_remaining <= 0) {
            g_dev.timer_remaining = 0;
            g_dev.timer_active    = 0;
            g_dev.power_on        = g_dev.timer_target_on;
            g_dev.current_watt    = calculate_watt(g_dev.type, g_dev.power_on,
                                                   g_dev.fan_speed, g_dev.ac_mode, g_dev.ac_temp);
            write_log(g_dev.log_file, "[TIMER] Hen gio kich hoat: Chuyen trang thai sang %s (Cong suat: %.1fW)",
                      g_dev.power_on ? "ON" : "OFF", g_dev.current_watt);
        }
    }

    g_dev.last_update_ts = now;
}

/* Tạo hoặc cập nhật Token gắn với App ID (áp dụng cơ chế LRU Eviction khi đầy sessions) */
const char* create_session_token(const char *app_id) {
    int free_slot = -1;
    int oldest_slot = -1;
    time_t oldest_ts = 0;
    time_t now = time(NULL);

    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (g_dev.sessions[i].active) {
            if (strcmp(g_dev.sessions[i].app_id, app_id) == 0) {
                generate_random_hex(g_dev.sessions[i].token, 16);
                g_dev.sessions[i].last_active_ts = now;
                return g_dev.sessions[i].token;
            }
            if (oldest_slot == -1 || g_dev.sessions[i].last_active_ts < oldest_ts) {
                oldest_ts = g_dev.sessions[i].last_active_ts;
                oldest_slot = i;
            }
        } else if (free_slot == -1) {
            free_slot = i;
        }
    }

    /* Nếu hết slot, thay thế phiên nhàn rỗi lâu nhất (LRU eviction) */
    int target_slot = (free_slot != -1) ? free_slot : (oldest_slot != -1 ? oldest_slot : 0);
    g_dev.sessions[target_slot].active = 1;
    strncpy(g_dev.sessions[target_slot].app_id, app_id, ID_LEN - 1);
    g_dev.sessions[target_slot].app_id[ID_LEN - 1] = '\0';
    generate_random_hex(g_dev.sessions[target_slot].token, 16);
    g_dev.sessions[target_slot].last_active_ts = now;
    return g_dev.sessions[target_slot].token;
}

/* Kiểm tra tính hợp lệ của Token và cập nhật thời gian hoạt động gần nhất */
const char* verify_token(const char *token) {
    if (token == NULL || strlen(token) == 0) return NULL;
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (g_dev.sessions[i].active && strcmp(g_dev.sessions[i].token, token) == 0) {
            g_dev.sessions[i].last_active_ts = time(NULL);
            return g_dev.sessions[i].app_id;
        }
    }
    return NULL;
}

/* Xử lý gói tin UDP quét thiết bị */
void handle_udp_discovery(int udp_fd) {
    char buf[256];
    struct sockaddr_in client_addr;
    socklen_t addr_len = sizeof(client_addr);

    ssize_t n = recvfrom(udp_fd, buf, sizeof(buf) - 1, 0,
                         (struct sockaddr *)&client_addr, &addr_len);
    if (n <= 0) return;

    buf[n] = '\0';
    /* Cắt bỏ \r\n */
    buf[strcspn(buf, "\r\n")] = '\0';

    if (strcmp(buf, "SCAN_REQ") == 0) {
        char resp[512];
        snprintf(resp, sizeof(resp), "SCAN_RES|%s|%s|%d|%s\r\n",
                 g_dev.id, device_type_to_str(g_dev.type), g_dev.tcp_port, g_dev.name);

        sendto(udp_fd, resp, strlen(resp), 0,
               (struct sockaddr *)&client_addr, addr_len);

        write_log(g_dev.log_file, "[DISCOVERY] Phan hoi lenh quet tu %s:%d",
                  inet_ntoa(client_addr.sin_addr), ntohs(client_addr.sin_port));
    }
}

/* Xử lý một dòng lệnh điều khiển TCP từ Client */
void handle_client_command(int client_fd, char *line) {
    /* Luôn cập nhật điện năng và thời gian trước khi xử lý lệnh mới */
    update_device_metrics();
    g_stats.total_requests++;

    char cmd_copy[MAX_LINE_LEN];
    strncpy(cmd_copy, line, sizeof(cmd_copy) - 1);
    cmd_copy[sizeof(cmd_copy) - 1] = '\0';

    char *saveptr = NULL;
    char *cmd = strtok_r(cmd_copy, "|", &saveptr);
    if (cmd == NULL) return;

    char resp[MAX_LINE_LEN];

    /* 0. Lệnh Kiểm tra kết nối (Healthcheck): PING */
    if (strcmp(cmd, "PING") == 0) {
        time_t uptime = time(NULL) - g_stats.start_time;
        snprintf(resp, sizeof(resp), "%d|PONG|%s|%ld",
                 STATUS_OK, g_dev.id, (long)uptime);
        send_line(client_fd, resp);
        return;
    }

    /* 1. Lệnh Xác thực: AUTH|<app_id>|<password> */
    if (strcmp(cmd, "AUTH") == 0) {
        char *app_id = strtok_r(NULL, "|", &saveptr);
        char *pass   = strtok_r(NULL, "|", &saveptr);

        if (!is_valid_identifier(app_id, ID_LEN) || !is_valid_identifier(pass, PASS_LEN)) {
            snprintf(resp, sizeof(resp), "%d|INVALID_PARAM", ERR_INVALID_PARAM);
            send_line(client_fd, resp);
            return;
        }

        if (strcmp(pass, g_dev.password) == 0) {
            const char *token = create_session_token(app_id);
            snprintf(resp, sizeof(resp), "%d|AUTH_OK|%s|%s|%s|%s|%s|%.1f",
                     STATUS_OK, token, g_dev.id, device_type_to_str(g_dev.type),
                     g_dev.name, g_dev.power_on ? "ON" : "OFF", g_dev.current_watt);
            send_line(client_fd, resp);
            write_log(g_dev.log_file, "[AUTH] AppID=%s xac thuc thanh cong -> Token=%s", app_id, token);
        } else {
            snprintf(resp, sizeof(resp), "%d|WRONG_PASSWORD", ERR_WRONG_PASSWORD);
            send_line(client_fd, resp);
            write_log_level(g_dev.log_file, LOG_LEVEL_WARN, "[AUTH] AppID=%s nhap sai mat khau!", app_id);
        }
        return;
    }

    /* Các lệnh sau đều yêu cầu Token ở tham số thứ 2 */
    char *token = strtok_r(NULL, "|", &saveptr);
    const char *app_id = verify_token(token);
    if (app_id == NULL) {
        snprintf(resp, sizeof(resp), "%d|UNAUTHORIZED", ERR_UNAUTHORIZED);
        send_line(client_fd, resp);
        write_log_level(g_dev.log_file, LOG_LEVEL_WARN, "[SECURITY] Tu choi lenh '%s' do Token khong hop le!", cmd);
        return;
    }

    /* 2. Lệnh Đổi mật khẩu: PASSWD|<token>|<old_pass>|<new_pass> */
    if (strcmp(cmd, "PASSWD") == 0) {
        char *old_p = strtok_r(NULL, "|", &saveptr);
        char *new_p = strtok_r(NULL, "|", &saveptr);

        if (!is_valid_identifier(old_p, PASS_LEN) || !is_valid_identifier(new_p, PASS_LEN)) {
            snprintf(resp, sizeof(resp), "%d|INVALID_PARAM", ERR_INVALID_PARAM);
        } else if (strcmp(old_p, g_dev.password) != 0) {
            snprintf(resp, sizeof(resp), "%d|WRONG_OLD_PASSWORD", ERR_WRONG_OLD_PASSWORD);
            write_log_level(g_dev.log_file, LOG_LEVEL_WARN, "[PASSWD] AppID=%s doi mat khau that bai (sai mat khau cu)", app_id);
        } else {
            strncpy(g_dev.password, new_p, sizeof(g_dev.password) - 1);
            g_dev.password[sizeof(g_dev.password) - 1] = '\0';
            snprintf(resp, sizeof(resp), "%d|PASSWD_OK", STATUS_OK);
            write_log(g_dev.log_file, "[PASSWD] AppID=%s da doi mat khau thiet bi thanh cong", app_id);
        }
        send_line(client_fd, resp);
    }
    /* 3. Lệnh Điều khiển Bật / Tắt: SET_POWER|<token>|<ON|OFF> */
    else if (strcmp(cmd, "SET_POWER") == 0) {
        char *state_str = strtok_r(NULL, "|", &saveptr);
        if (!is_valid_power_state(state_str)) {
            snprintf(resp, sizeof(resp), "%d|INVALID_PARAM", ERR_INVALID_PARAM);
        } else {
            g_dev.power_on = (strcasecmp(state_str, "ON") == 0) ? 1 : 0;
            g_dev.current_watt = calculate_watt(g_dev.type, g_dev.power_on,
                                                g_dev.fan_speed, g_dev.ac_mode, g_dev.ac_temp);
            snprintf(resp, sizeof(resp), "%d|POWER_OK|%s|%.1f",
                     STATUS_OK, g_dev.power_on ? "ON" : "OFF", g_dev.current_watt);
            write_log(g_dev.log_file, "[CONTROL] AppID=%s chuyen trang thai: %s (Cong suat: %.1fW)",
                      app_id, g_dev.power_on ? "ON" : "OFF", g_dev.current_watt);
        }
        send_line(client_fd, resp);
    }
    /* 4. Lệnh Hẹn giờ: SET_TIMER|<token>|<seconds>|<ON|OFF> */
    else if (strcmp(cmd, "SET_TIMER") == 0) {
        char *sec_str   = strtok_r(NULL, "|", &saveptr);
        char *state_str = strtok_r(NULL, "|", &saveptr);

        int secs = 0;
        if (!parse_strict_int(sec_str, &secs) || !is_valid_timer_seconds(secs) ||
            !is_valid_power_state(state_str)) {
            snprintf(resp, sizeof(resp), "%d|INVALID_PARAM", ERR_INVALID_PARAM);
        } else if (secs == 0) {
            g_dev.timer_active = 0;
            g_dev.timer_remaining = 0;
            snprintf(resp, sizeof(resp), "%d|TIMER_CANCELLED", STATUS_OK);
            write_log(g_dev.log_file, "[TIMER] AppID=%s da huy hen gio", app_id);
        } else {
            g_dev.timer_active = 1;
            g_dev.timer_remaining = secs;
            g_dev.timer_target_on = (strcasecmp(state_str, "ON") == 0) ? 1 : 0;
            snprintf(resp, sizeof(resp), "%d|TIMER_OK|%d|%s",
                     STATUS_OK, secs, g_dev.timer_target_on ? "ON" : "OFF");
            write_log(g_dev.log_file, "[TIMER] AppID=%s dat hen gio: sau %d giay se %s",
                      app_id, secs, g_dev.timer_target_on ? "ON" : "OFF");
        }
        send_line(client_fd, resp);
    }
    /* 5. Lệnh Điều chỉnh tốc độ gió Quạt: SET_FAN|<token>|<1|2|3> */
    else if (strcmp(cmd, "SET_FAN") == 0) {
        char *spd_str = strtok_r(NULL, "|", &saveptr);
        int spd = 0;
        if (g_dev.type != DEV_FAN || !parse_strict_int(spd_str, &spd) || !is_valid_fan_speed(spd)) {
            snprintf(resp, sizeof(resp), "%d|INVALID_PARAM", ERR_INVALID_PARAM);
        } else {
            g_dev.fan_speed = spd;
            g_dev.current_watt = calculate_watt(g_dev.type, g_dev.power_on,
                                                g_dev.fan_speed, g_dev.ac_mode, g_dev.ac_temp);
            snprintf(resp, sizeof(resp), "%d|FAN_OK|%d|%.1f",
                     STATUS_OK, g_dev.fan_speed, g_dev.current_watt);
            write_log(g_dev.log_file, "[CONTROL] AppID=%s chinh toc do quat: Muc %d (Cong suat: %.1fW)",
                      app_id, g_dev.fan_speed, g_dev.current_watt);
        }
        send_line(client_fd, resp);
    }
    /* 6. Lệnh Điều chỉnh chế độ & nhiệt độ Điều hòa: SET_AC|<token>|<COOL|HEAT|DRY>|<18..30> */
    else if (strcmp(cmd, "SET_AC") == 0) {
        char *mode_str = strtok_r(NULL, "|", &saveptr);
        char *temp_str = strtok_r(NULL, "|", &saveptr);

        int temp = 0;
        if (g_dev.type != DEV_AC || !is_valid_ac_mode_str(mode_str) ||
            !parse_strict_int(temp_str, &temp) || !is_valid_ac_temp(temp)) {
            snprintf(resp, sizeof(resp), "%d|INVALID_PARAM", ERR_INVALID_PARAM);
        } else {
            g_dev.ac_mode = str_to_ac_mode(mode_str);
            g_dev.ac_temp = temp;
            g_dev.current_watt = calculate_watt(g_dev.type, g_dev.power_on,
                                                g_dev.fan_speed, g_dev.ac_mode, g_dev.ac_temp);
            snprintf(resp, sizeof(resp), "%d|AC_OK|%s|%d|%.1f",
                     STATUS_OK, ac_mode_to_str(g_dev.ac_mode), g_dev.ac_temp, g_dev.current_watt);
            write_log(g_dev.log_file, "[CONTROL] AppID=%s chinh Dieu hoa: Che do=%s, Nhiet do=%dC (Cong suat: %.1fW)",
                      app_id, ac_mode_to_str(g_dev.ac_mode), g_dev.ac_temp, g_dev.current_watt);
        }
        send_line(client_fd, resp);
    }
    /* 7. Lệnh Lấy thông tin chi tiết thiết bị: GET_INFO|<token> */
    else if (strcmp(cmd, "GET_INFO") == 0) {
        snprintf(resp, sizeof(resp),
                 "%d|INFO|%s|%s|%s|%s|%.1f|%d|%s|%d|%d|%s|%ld|%ld|%ld|%.4f",
                 STATUS_OK,
                 g_dev.id,
                 device_type_to_str(g_dev.type),
                 g_dev.name,
                 g_dev.power_on ? "ON" : "OFF",
                 g_dev.current_watt,
                 g_dev.fan_speed,
                 ac_mode_to_str(g_dev.ac_mode),
                 g_dev.ac_temp,
                 g_dev.timer_active ? g_dev.timer_remaining : 0,
                 g_dev.timer_active ? (g_dev.timer_target_on ? "ON" : "OFF") : "NONE",
                 g_dev.day_seconds,
                 g_dev.month_seconds,
                 g_dev.year_seconds,
                 g_dev.total_energy_wh);
        send_line(client_fd, resp);
        write_log(g_dev.log_file, "[INFO] AppID=%s truy van thong tin chi tiet thiet bi", app_id);
    }
    /* 8. Lệnh Truy vấn Thống kê Tải & Hiệu năng: GET_METRICS|<token> */
    else if (strcmp(cmd, "GET_METRICS") == 0) {
        time_t uptime = time(NULL) - g_stats.start_time;
        snprintf(resp, sizeof(resp),
                 "%d|METRICS|%ld|%ld|%ld|%ld|%ld|%ld",
                 STATUS_OK,
                 g_stats.total_connections,
                 g_stats.active_connections,
                 g_stats.peak_connections,
                 g_stats.total_requests,
                 g_stats.rejected_connections,
                 (long)uptime);
        send_line(client_fd, resp);
    }
    else {
        snprintf(resp, sizeof(resp), "%d|UNKNOWN_CMD", ERR_UNKNOWN_CMD);
        send_line(client_fd, resp);
    }
}

/* Xóa một client khỏi mảng thăm dò pollfd */
void remove_poll_client(struct pollfd *fds, nfds_t *nfds, int index) {
    close(fds[index].fd);
    if (index < (int)(*nfds) - 1) {
        fds[index] = fds[*nfds - 1];
    }
    (*nfds)--;
    if (g_stats.active_connections > 0) {
        g_stats.active_connections--;
    }
}

#ifndef DEVICE_SERVER_UNIT_TEST
int main(int argc, char *argv[]) {
    if (argc < 5) {
        printf("Cach dung: %s <DEV_ID> <LIGHT|FAN|AC> <TCP_PORT> <PASSWORD> [TEN_THIET_BI]\n", argv[0]);
        printf("Vi du    : %s LIGHT01 LIGHT 8001 123456 Den_Phong_Khach\n", argv[0]);
        printf("           %s FAN01   FAN   8002 123456 Quat_Phong_Ngu\n", argv[0]);
        printf("           %s AC01    AC    8003 123456 Dieu_Hoa_Phong_Khach\n", argv[0]);
        return 1;
    }

    int tcp_port = 0;
    if (!parse_strict_int(argv[3], &tcp_port) || tcp_port < 1 || tcp_port > 65535) {
        fprintf(stderr, "Loi: TCP_PORT khong hop le '%s' (phai trong khoang 1..65535)\n", argv[3]);
        return 1;
    }

    const char *dev_name = (argc >= 6) ? argv[5] : NULL;
    init_device(argv[1], argv[2], tcp_port, argv[4], dev_name);

    /* 1. Tạo UDP Socket lắng nghe lệnh Quét trên cổng 9999 */
    int udp_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (udp_fd < 0) {
        perror("socket(UDP) failed");
        return 1;
    }

    int opt = 1;
    setsockopt(udp_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#ifdef SO_REUSEPORT
    setsockopt(udp_fd, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt));
#endif

    struct sockaddr_in udp_addr;
    memset(&udp_addr, 0, sizeof(udp_addr));
    udp_addr.sin_family      = AF_INET;
    udp_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    udp_addr.sin_port        = htons(DISCOVERY_UDP_PORT);

    if (bind(udp_fd, (struct sockaddr *)&udp_addr, sizeof(udp_addr)) < 0) {
        perror("bind(UDP 9999) failed");
        close(udp_fd);
        return 1;
    }

    /* 2. Tạo TCP Listener Socket lắng nghe kết nối điều khiển */
    int tcp_listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (tcp_listener < 0) {
        perror("socket(TCP) failed");
        close(udp_fd);
        return 1;
    }

    setsockopt(tcp_listener, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in tcp_addr;
    memset(&tcp_addr, 0, sizeof(tcp_addr));
    tcp_addr.sin_family      = AF_INET;
    tcp_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    tcp_addr.sin_port        = htons(g_dev.tcp_port);

    if (bind(tcp_listener, (struct sockaddr *)&tcp_addr, sizeof(tcp_addr)) < 0) {
        perror("bind(TCP) failed");
        close(udp_fd);
        close(tcp_listener);
        return 1;
    }

    if (listen(tcp_listener, 128) < 0) {
        perror("listen() failed");
        close(udp_fd);
        close(tcp_listener);
        return 1;
    }

    /* 3. Cài đặt cơ chế vào/ra ghép kênh bằng poll() (Tiêu chí 2: 2 điểm) */
    struct pollfd fds[MAX_CLIENTS + 2];
    nfds_t nfds = 2;

    fds[0].fd     = udp_fd;
    fds[0].events = POLLIN;

    fds[1].fd     = tcp_listener;
    fds[1].events = POLLIN;

    signal(SIGINT, handle_shutdown_signal);
    signal(SIGTERM, handle_shutdown_signal);
    signal(SIGPIPE, SIG_IGN);

    g_stats.start_time = time(NULL);

    write_log_level(g_dev.log_file, LOG_LEVEL_INFO,
                    "Thiet bi san sang! UDP Discovery Port=%d, TCP Control Port=%d (MAX_CLIENTS=%d)",
                    DISCOVERY_UDP_PORT, g_dev.tcp_port, MAX_CLIENTS);

    /* Vòng lặp chính thăm dò sự kiện với chu kỳ timeout = 1000ms (1 giây) */
    while (g_running) {
        int ret = poll(fds, nfds, 1000);
        if (ret < 0) {
            if (errno == EINTR) continue;
            perror("poll() failed");
            break;
        }

        /* Cập nhật bộ đếm thời gian, hẹn giờ và điện năng mỗi giây */
        update_device_metrics();

        if (ret == 0) {
            /* Hết 1 giây timeout mà không có gói tin mạng nào -> tiếp tục vòng lặp */
            continue;
        }

        /* Kiểm tra sự kiện trên UDP Discovery Socket */
        if (fds[0].revents & POLLIN) {
            handle_udp_discovery(udp_fd);
        }

        /* Kiểm tra sự kiện có Client mới kết nối vào TCP Listener */
        if (fds[1].revents & POLLIN) {
            struct sockaddr_in cli_addr;
            socklen_t cli_len = sizeof(cli_addr);
            int client_fd = accept(tcp_listener, (struct sockaddr *)&cli_addr, &cli_len);
            if (client_fd >= 0) {
                g_stats.total_connections++;
                if (nfds < MAX_CLIENTS + 2) {
                    /* Cài đặt socket receive timeout để giải phóng kết nối treo/slowloris */
                    struct timeval tv;
                    tv.tv_sec = 5;
                    tv.tv_usec = 0;
                    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));

                    fds[nfds].fd     = client_fd;
                    fds[nfds].events = POLLIN;
                    nfds++;

                    g_stats.active_connections++;
                    if (g_stats.active_connections > g_stats.peak_connections) {
                        g_stats.peak_connections = g_stats.active_connections;
                    }

                    write_log(g_dev.log_file, "[CONNECT] Client moi ket noi tu %s:%d (fd=%d, active=%ld)",
                              inet_ntoa(cli_addr.sin_addr), ntohs(cli_addr.sin_port), client_fd, g_stats.active_connections);
                } else {
                    g_stats.rejected_connections++;
                    write_log_level(g_dev.log_file, LOG_LEVEL_WARN,
                                    "[OVERLOAD] Tu choi ket noi tu %s:%d: Vuot nguong MAX_CLIENTS (%d)!",
                                    inet_ntoa(cli_addr.sin_addr), ntohs(cli_addr.sin_port), MAX_CLIENTS);
                    close(client_fd);
                }
            }
        }

        /* Kiểm tra sự kiện dữ liệu gửi đến từ các TCP Client đang kết nối */
        for (int i = 2; i < (int)nfds; i++) {
            if (fds[i].revents & (POLLIN | POLLERR | POLLHUP)) {
                char line[MAX_LINE_LEN];
                int n = recv_line(fds[i].fd, line, sizeof(line));
                if (n <= 0) {
                    write_log(g_dev.log_file, "[DISCONNECT] Client fd=%d ngat ket noi", fds[i].fd);
                    remove_poll_client(fds, &nfds, i);
                    i--;
                } else {
                    handle_client_command(fds[i].fd, line);
                }
            }
        }
    }

    write_log_level(g_dev.log_file, LOG_LEVEL_INFO,
                    "[SHUTDOWN] Nhan tin hieu dung he thong, dang dong cac ket noi... "
                    "(Tong ket noi: %ld, Cao diem: %ld, Requests: %ld, Tu choi: %ld)",
                    g_stats.total_connections, g_stats.peak_connections,
                    g_stats.total_requests, g_stats.rejected_connections);
    for (int i = 2; i < (int)nfds; i++) {
        close(fds[i].fd);
    }
    close(udp_fd);
    close(tcp_listener);
    return 0;
}
#else
/* ==================== TEST HOOKS (CHI BIEN DICH KHI UNIT TEST) ==================== */

int dev_test_parse_strict_int(const char *str, int *out) {
    return parse_strict_int(str, out);
}

int dev_test_trigger_shutdown_signal(int sig) {
    g_running = 1;
    handle_shutdown_signal(sig);
    int after = (int)g_running;
    g_running = 1;
    return after;
}

void dev_test_set_log_file(const char *path) {
    if (path == NULL) return;
    strncpy(g_dev.log_file, path, sizeof(g_dev.log_file) - 1);
    g_dev.log_file[sizeof(g_dev.log_file) - 1] = '\0';
}

void dev_test_reset_stats(time_t start_ts) {
    memset(&g_stats, 0, sizeof(g_stats));
    g_stats.start_time = start_ts;
}

void dev_test_rewind_clock(long delta_sec, int force_day, int force_month, int force_year) {
    g_dev.last_update_ts = time(NULL) - delta_sec;
    if (force_day >= 0)   g_dev.last_day   = force_day;
    if (force_month >= 0) g_dev.last_month = force_month;
    if (force_year >= 0)  g_dev.last_year  = force_year;
}

void dev_test_set_session_ts(int idx, time_t ts) {
    if (idx >= 0 && idx < MAX_SESSIONS) {
        g_dev.sessions[idx].last_active_ts = ts;
    }
}

void dev_test_get_state_summary(int *power_on, double *watt, int *timer_active,
                                int *timer_rem, long *day_s, long *month_s,
                                long *year_s, double *energy_wh) {
    if (power_on)     *power_on     = g_dev.power_on;
    if (watt)         *watt         = g_dev.current_watt;
    if (timer_active) *timer_active = g_dev.timer_active;
    if (timer_rem)    *timer_rem    = g_dev.timer_remaining;
    if (day_s)        *day_s        = g_dev.day_seconds;
    if (month_s)      *month_s      = g_dev.month_seconds;
    if (year_s)       *year_s       = g_dev.year_seconds;
    if (energy_wh)    *energy_wh    = g_dev.total_energy_wh;
}
#endif
