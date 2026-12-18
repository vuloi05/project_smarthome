#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <poll.h>
#include <signal.h>
#include <time.h>

#include "../common/protocol.h"
#include "../common/net_utils.h"
#include "home_manager.h"
#include "web_utils.h"

#define DB_FILE          "client_data.db"
#define DEFAULT_WEB_PORT 8080

static volatile sig_atomic_t g_running = 1;
static UserAppData g_app;
static time_t g_web_start_time = 0;
static long g_http_requests = 0;

static void handle_shutdown_signal(int sig) {
    (void)sig;
    g_running = 0;
}

/* ==================== GIAO TIẾP TCP/UDP VỚI THIẾT BỊ ==================== */

int send_device_tcp_cmd_fast(const char *ip, int port, const char *cmd_line, char *resp_buf, size_t resp_size, int timeout_ms) {
    int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock < 0) return -1;

    struct timeval tv;
    tv.tv_sec  = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port   = htons(port);
    if (inet_pton(AF_INET, ip, &server_addr.sin_addr) <= 0) {
        close(sock);
        return -1;
    }

    if (connect(sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        close(sock);
        return -1;
    }

    if (send_line(sock, cmd_line) < 0) {
        close(sock);
        return -1;
    }

    int n = recv_line(sock, resp_buf, resp_size);
    close(sock);
    return (n > 0) ? 0 : -1;
}

/* ==================== GIAO DIỆN WEB HTML5/JS NHÚNG ==================== */
#include "dashboard_html.h"

/* ==================== CÁC HÀM XỬ LÝ API HTTP ==================== */

void handle_api_state(int client_fd) {
    home_load(&g_app, DB_FILE);

    const size_t json_cap = 65536;
    char *json = malloc(json_cap);
    if (!json) return;
    size_t offset = 0;
    char chunk[1024];

    snprintf(chunk, sizeof(chunk), "{\"app_id\":\"%s\",\"houses\":[", g_app.app_id);
    safe_append_str(json, json_cap, &offset, chunk);

    int first = 1;
    for (int i = 0; i < MAX_HOUSES; i++) {
        if (g_app.houses[i].used) {
            char ename[128];
            json_escape(g_app.houses[i].name, ename, sizeof(ename));
            snprintf(chunk, sizeof(chunk), "%s{\"house_id\":%d,\"name\":\"%s\"}",
                     first ? "" : ",", g_app.houses[i].house_id, ename);
            safe_append_str(json, json_cap, &offset, chunk);
            first = 0;
        }
    }

    safe_append_str(json, json_cap, &offset, "],\"rooms\":[");
    first = 1;
    for (int i = 0; i < MAX_ROOMS; i++) {
        if (g_app.rooms[i].used) {
            char ename[128];
            json_escape(g_app.rooms[i].name, ename, sizeof(ename));
            snprintf(chunk, sizeof(chunk), "%s{\"room_id\":%d,\"house_id\":%d,\"name\":\"%s\"}",
                     first ? "" : ",", g_app.rooms[i].room_id,
                     g_app.rooms[i].house_id, ename);
            safe_append_str(json, json_cap, &offset, chunk);
            first = 0;
        }
    }

    safe_append_str(json, json_cap, &offset, "],\"devices\":[");
    first = 1;
    for (int i = 0; i < MAX_USER_DEVICES; i++) {
        if (!g_app.devices[i].used) continue;
        ManagedDevice *d = &g_app.devices[i];

        int auth = (strlen(d->token) > 0);
        int online = 0;
        char power[16] = "OFF";
        double watt = 0.0, total_wh = 0.0;
        int fan_speed = 1, ac_temp = 24, timer_rem = 0;
        char ac_mode[16] = "COOL", timer_act[16] = "OFF";
        long day_sec = 0, month_sec = 0, year_sec = 0;

        if (auth) {
            char cmd[128], resp[MAX_LINE_LEN];
            snprintf(cmd, sizeof(cmd), "GET_INFO|%s", d->token);
            if (send_device_tcp_cmd_fast(d->ip, d->tcp_port, cmd, resp, sizeof(resp), 400) == 0) {
                if (strncmp(resp, "100|INFO|", 9) == 0) {
                    online = 1;
                    char *fields[20];
                    int fc = 0;
                    char *saveptr = NULL;
                    char *tok = strtok_r(resp, "|", &saveptr);
                    while (tok && fc < 20) {
                        fields[fc++] = tok;
                        tok = strtok_r(NULL, "|", &saveptr);
                    }
                    if (fc >= 16) {
                        strncpy(power, fields[5], sizeof(power) - 1);
                        watt      = atof(fields[6]);
                        fan_speed = atoi(fields[7]);
                        strncpy(ac_mode, fields[8], sizeof(ac_mode) - 1);
                        ac_temp   = atoi(fields[9]);
                        timer_rem = atoi(fields[10]);
                        strncpy(timer_act, fields[11], sizeof(timer_act) - 1);
                        day_sec   = atol(fields[12]);
                        month_sec = atol(fields[13]);
                        year_sec  = atol(fields[14]);
                        total_wh  = atof(fields[15]);
                    }
                } else if (strncmp(resp, "203|", 4) == 0) {
                    d->token[0] = '\0';
                    auth = 0;
                    home_save(&g_app, DB_FILE);
                }
            }
        }

        char ename[128];
        json_escape(d->name, ename, sizeof(ename));
        snprintf(chunk, sizeof(chunk),
            "%s{\"dev_id\":\"%s\",\"room_id\":%d,\"type\":\"%s\",\"name\":\"%s\","
            "\"ip\":\"%s\",\"tcp_port\":%d,\"authenticated\":%s,\"online\":%s,"
            "\"power\":\"%s\",\"watt\":%.2f,\"fan_speed\":%d,\"ac_mode\":\"%s\","
            "\"ac_temp\":%d,\"timer_rem\":%d,\"timer_act\":\"%s\","
            "\"day_sec\":%ld,\"month_sec\":%ld,\"year_sec\":%ld,\"total_wh\":%.4f}",
            first ? "" : ",",
            d->dev_id, d->room_id, device_type_to_str(d->type), ename,
            d->ip, d->tcp_port, auth ? "true" : "false", online ? "true" : "false",
            power, watt, fan_speed, ac_mode, ac_temp, timer_rem, timer_act,
            day_sec, month_sec, year_sec, total_wh);
        safe_append_str(json, json_cap, &offset, chunk);
        first = 0;
    }

    safe_append_str(json, json_cap, &offset, "]}");
    send_http_response(client_fd, "application/json", json);
    free(json);
}

void handle_api_scan(int client_fd, const char *query) {
    char custom_ip[64] = {0};
    get_query_param(query, "ip", custom_ip, sizeof(custom_ip));

    int udp_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (udp_sock < 0) {
        send_http_response(client_fd, "application/json", "{\"devices\":[]}");
        return;
    }

    int broadcast_enable = 1;
    setsockopt(udp_sock, SOL_SOCKET, SO_BROADCAST, &broadcast_enable, sizeof(broadcast_enable));

    const char *scan_msg = "SCAN_REQ\r\n";
    struct sockaddr_in bcast_addr;
    memset(&bcast_addr, 0, sizeof(bcast_addr));
    bcast_addr.sin_family = AF_INET;
    bcast_addr.sin_port   = htons(DISCOVERY_UDP_PORT);

    const char *targets[] = { "255.255.255.255", "127.255.255.255", "192.168.4.255", "192.168.4.1" };
    for (int i = 0; i < 4; i++) {
        bcast_addr.sin_addr.s_addr = inet_addr(targets[i]);
        sendto(udp_sock, scan_msg, strlen(scan_msg), 0,
               (struct sockaddr *)&bcast_addr, sizeof(bcast_addr));
    }

    if (strlen(custom_ip) > 0) {
        bcast_addr.sin_addr.s_addr = inet_addr(custom_ip);
        sendto(udp_sock, scan_msg, strlen(scan_msg), 0,
               (struct sockaddr *)&bcast_addr, sizeof(bcast_addr));
    }

    ScannedDevice found[MAX_SCANNED_DEVS];
    int found_count = 0;
    struct pollfd pfd = { .fd = udp_sock, .events = POLLIN };

    while (found_count < MAX_SCANNED_DEVS) {
        int ret = poll(&pfd, 1, 800);
        if (ret <= 0) break;

        if (pfd.revents & POLLIN) {
            char buf[512];
            struct sockaddr_in from_addr;
            socklen_t from_len = sizeof(from_addr);
            ssize_t n = recvfrom(udp_sock, buf, sizeof(buf) - 1, 0,
                                 (struct sockaddr *)&from_addr, &from_len);
            if (n > 0) {
                buf[n] = '\0';
                buf[strcspn(buf, "\r\n")] = '\0';

                char *saveptr = NULL;
                char *tag   = strtok_r(buf, "|", &saveptr);
                char *did   = strtok_r(NULL, "|", &saveptr);
                char *tstr  = strtok_r(NULL, "|", &saveptr);
                char *pstr  = strtok_r(NULL, "|", &saveptr);
                char *dname = strtok_r(NULL, "|", &saveptr);

                if (tag && strcmp(tag, "SCAN_RES") == 0 && did && tstr && pstr) {
                    int dup = 0;
                    for (int i = 0; i < found_count; i++) {
                        if (strcasecmp(found[i].dev_id, did) == 0) { dup = 1; break; }
                    }
                    if (!dup) {
                        strncpy(found[found_count].dev_id, did, ID_LEN - 1);
                        found[found_count].type = str_to_device_type(tstr);
                        strncpy(found[found_count].name, dname ? dname : did, NAME_LEN - 1);
                        strncpy(found[found_count].ip, inet_ntoa(from_addr.sin_addr), 63);
                        found[found_count].tcp_port = atoi(pstr);
                        found_count++;
                    }
                }
            }
        }
    }
    close(udp_sock);

    char json[8192];
    size_t offset = 0;
    safe_append_str(json, sizeof(json), &offset, "{\"devices\":[");
    for (int i = 0; i < found_count; i++) {
        char ename[128], item[512];
        json_escape(found[i].name, ename, sizeof(ename));
        snprintf(item, sizeof(item),
            "%s{\"dev_id\":\"%s\",\"type\":\"%s\",\"name\":\"%s\",\"ip\":\"%s\",\"tcp_port\":%d}",
            (i == 0) ? "" : ",", found[i].dev_id, device_type_to_str(found[i].type),
            ename, found[i].ip, found[i].tcp_port);
        safe_append_str(json, sizeof(json), &offset, item);
    }
    safe_append_str(json, sizeof(json), &offset, "]}");
    send_http_response(client_fd, "application/json", json);
}

/* ==================== VÒNG LẶP HTTP SERVER TRUNG TÂM ==================== */

void handle_http_client(int client_fd) {
    char req[2048];
    ssize_t n = recv(client_fd, req, sizeof(req) - 1, 0);
    if (n <= 0) return;
    req[n] = '\0';

    char method[16] = {0}, uri[1024] = {0}, query[1024] = {0};
    if (!parse_http_request_line(req, method, sizeof(method), uri, sizeof(uri), query, sizeof(query))) {
        return;
    }

    g_http_requests++;

    if (strcmp(uri, "/") == 0) {
        send_http_response(client_fd, "text/html", DASHBOARD_HTML);
    } else if (strcmp(uri, "/api/health") == 0) {
        home_load(&g_app, DB_FILE);
        int h_cnt = 0, r_cnt = 0, d_cnt = 0;
        for (int i = 0; i < MAX_HOUSES; i++) {
            if (g_app.houses[i].used) h_cnt++;
        }
        for (int i = 0; i < MAX_ROOMS; i++) {
            if (g_app.rooms[i].used) r_cnt++;
        }
        for (int i = 0; i < MAX_USER_DEVICES; i++) {
            if (g_app.devices[i].used) d_cnt++;
        }
        long uptime = (g_web_start_time > 0) ? (long)(time(NULL) - g_web_start_time) : 0;
        char json[512];
        snprintf(json, sizeof(json),
                 "{\"ok\":true,\"status\":\"UP\",\"app_id\":\"%s\",\"uptime_sec\":%ld,"
                 "\"total_http_requests\":%ld,\"houses\":%d,\"rooms\":%d,\"devices\":%d}",
                 g_app.app_id, uptime, g_http_requests, h_cnt, r_cnt, d_cnt);
        send_http_response(client_fd, "application/json", json);
    } else if (strcmp(uri, "/api/state") == 0) {
        handle_api_state(client_fd);
    } else if (strcmp(uri, "/api/scan") == 0) {
        handle_api_scan(client_fd, query);
    } else if (strcmp(uri, "/api/house/add") == 0) {
        home_load(&g_app, DB_FILE);
        char name[NAME_LEN];
        if (get_query_param(query, "name", name, sizeof(name)) && strlen(name) > 0) {
            house_add(&g_app, name);
            home_save(&g_app, DB_FILE);
        }
        send_http_response(client_fd, "application/json", "{\"ok\":true}");
    } else if (strcmp(uri, "/api/house/delete") == 0) {
        home_load(&g_app, DB_FILE);
        char id_str[32];
        if (get_query_param(query, "id", id_str, sizeof(id_str))) {
            house_delete(&g_app, atoi(id_str));
            home_save(&g_app, DB_FILE);
        }
        send_http_response(client_fd, "application/json", "{\"ok\":true}");
    } else if (strcmp(uri, "/api/room/add") == 0) {
        home_load(&g_app, DB_FILE);
        char hid_str[32], name[NAME_LEN];
        if (get_query_param(query, "house_id", hid_str, sizeof(hid_str)) &&
            get_query_param(query, "name", name, sizeof(name)) && strlen(name) > 0) {
            room_add(&g_app, atoi(hid_str), name);
            home_save(&g_app, DB_FILE);
        }
        send_http_response(client_fd, "application/json", "{\"ok\":true}");
    } else if (strcmp(uri, "/api/room/delete") == 0) {
        home_load(&g_app, DB_FILE);
        char id_str[32];
        if (get_query_param(query, "id", id_str, sizeof(id_str))) {
            room_delete(&g_app, atoi(id_str));
            home_save(&g_app, DB_FILE);
        }
        send_http_response(client_fd, "application/json", "{\"ok\":true}");
    } else if (strcmp(uri, "/api/device/add") == 0) {
        home_load(&g_app, DB_FILE);
        char rid[32], did[ID_LEN], type[32], name[NAME_LEN], ip[64], port[32];
        if (get_query_param(query, "room_id", rid, sizeof(rid)) &&
            get_query_param(query, "dev_id", did, sizeof(did)) &&
            get_query_param(query, "type", type, sizeof(type)) &&
            get_query_param(query, "name", name, sizeof(name)) &&
            get_query_param(query, "ip", ip, sizeof(ip)) &&
            get_query_param(query, "port", port, sizeof(port))) {
            int res = device_add_to_room(&g_app, atoi(rid), did, str_to_device_type(type), name, ip, atoi(port));
            home_save(&g_app, DB_FILE);
            if (res == 0)
                send_http_response(client_fd, "application/json", "{\"ok\":true,\"msg\":\"Đã thêm thiết bị vào phòng!\"}");
            else
                send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Thiết bị đã tồn tại hoặc lỗi phòng!\"}");
        } else {
            send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Thiếu tham số!\"}");
        }
    } else if (strcmp(uri, "/api/device/delete") == 0) {
        home_load(&g_app, DB_FILE);
        char did[ID_LEN];
        if (get_query_param(query, "dev_id", did, sizeof(did))) {
            device_remove(&g_app, did);
            home_save(&g_app, DB_FILE);
        }
        send_http_response(client_fd, "application/json", "{\"ok\":true}");
    } else if (strcmp(uri, "/api/device/auth") == 0) {
        home_load(&g_app, DB_FILE);
        char did[ID_LEN], pass[PASS_LEN];
        get_query_param(query, "dev_id", did, sizeof(did));
        get_query_param(query, "pass", pass, sizeof(pass));
        ManagedDevice *d = device_find(&g_app, did);
        if (!d) {
            send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Không tìm thấy thiết bị!\"}");
            return;
        }
        char cmd[256], resp[MAX_LINE_LEN];
        snprintf(cmd, sizeof(cmd), "AUTH|%s|%s", g_app.app_id, pass);
        if (send_device_tcp_cmd_fast(d->ip, d->tcp_port, cmd, resp, sizeof(resp), 2000) == 0 &&
            strncmp(resp, "100|AUTH_OK|", 12) == 0) {
            char *saveptr = NULL;
            strtok_r(resp, "|", &saveptr);
            strtok_r(NULL, "|", &saveptr);
            char *token = strtok_r(NULL, "|", &saveptr);
            if (token) {
                strncpy(d->token, token, TOKEN_LEN - 1);
                home_save(&g_app, DB_FILE);
                send_http_response(client_fd, "application/json", "{\"ok\":true,\"msg\":\"Xác thực thành công! Đã lưu Token.\"}");
                return;
            }
        }
        send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Sai mật khẩu hoặc mất kết nối TCP!\"}");
    } else if (strcmp(uri, "/api/device/passwd") == 0) {
        home_load(&g_app, DB_FILE);
        char did[ID_LEN], old_p[PASS_LEN], new_p[PASS_LEN];
        get_query_param(query, "dev_id", did, sizeof(did));
        get_query_param(query, "old_pass", old_p, sizeof(old_p));
        get_query_param(query, "new_pass", new_p, sizeof(new_p));
        ManagedDevice *d = device_find(&g_app, did);
        if (!d || strlen(d->token) == 0) {
            send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Chưa xác thực thiết bị!\"}");
            return;
        }
        char cmd[256], resp[MAX_LINE_LEN];
        snprintf(cmd, sizeof(cmd), "PASSWD|%s|%s|%s", d->token, old_p, new_p);
        if (send_device_tcp_cmd_fast(d->ip, d->tcp_port, cmd, resp, sizeof(resp), 2000) == 0 &&
            strncmp(resp, "100|PASSWD_OK", 13) == 0) {
            send_http_response(client_fd, "application/json", "{\"ok\":true,\"msg\":\"Đổi mật khẩu thiết bị thành công!\"}");
        } else {
            send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Đổi mật khẩu thất bại!\"}");
        }
    } else if (strcmp(uri, "/api/device/cmd") == 0) {
        home_load(&g_app, DB_FILE);
        char did[ID_LEN], raw_cmd[128];
        get_query_param(query, "dev_id", did, sizeof(did));
        get_query_param(query, "cmd", raw_cmd, sizeof(raw_cmd));
        ManagedDevice *d = device_find(&g_app, did);
        if (!d || strlen(d->token) == 0) {
            send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Thiết bị chưa được xác thực!\"}");
            return;
        }
        /* Tách tên lệnh đầu và ghép token vào giữa: vd SET_POWER|ON -> SET_POWER|<token>|ON */
        char full_cmd[256], resp[MAX_LINE_LEN];
        if (!build_device_command_with_token(raw_cmd, d->token, full_cmd, sizeof(full_cmd))) {
            send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Lệnh không hợp lệ!\"}");
            return;
        }
        if (send_device_tcp_cmd_fast(d->ip, d->tcp_port, full_cmd, resp, sizeof(resp), 2000) == 0 &&
            strncmp(resp, "100|", 4) == 0) {
            char out[512], eresp[256];
            json_escape(resp, eresp, sizeof(eresp));
            snprintf(out, sizeof(out), "{\"ok\":true,\"msg\":\"Lệnh thành công: %s\"}", eresp);
            send_http_response(client_fd, "application/json", out);
        } else {
            send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Thiết bị từ chối hoặc mất kết nối!\"}");
        }
    } else if (strcmp(uri, "/api/device/metrics") == 0) {
        home_load(&g_app, DB_FILE);
        char did[ID_LEN];
        get_query_param(query, "dev_id", did, sizeof(did));
        ManagedDevice *d = device_find(&g_app, did);
        if (!d || strlen(d->token) == 0) {
            send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Thiết bị chưa được xác thực!\"}");
            return;
        }
        char cmd[128], resp[MAX_LINE_LEN];
        snprintf(cmd, sizeof(cmd), "GET_METRICS|%s", d->token);
        if (send_device_tcp_cmd_fast(d->ip, d->tcp_port, cmd, resp, sizeof(resp), 1500) == 0 &&
            strncmp(resp, "100|METRICS|", 12) == 0) {
            long total_conn = 0, active_conn = 0, peak_conn = 0, total_req = 0, rejected_conn = 0, dev_uptime = 0;
            if (sscanf(resp + 12, "%ld|%ld|%ld|%ld|%ld|%ld",
                       &total_conn, &active_conn, &peak_conn, &total_req, &rejected_conn, &dev_uptime) == 6) {
                char out[512];
                snprintf(out, sizeof(out),
                         "{\"ok\":true,\"dev_id\":\"%s\",\"total_connections\":%ld,"
                         "\"active_connections\":%ld,\"peak_connections\":%ld,"
                         "\"total_requests\":%ld,\"rejected_connections\":%ld,\"uptime_sec\":%ld}",
                         d->dev_id, total_conn, active_conn, peak_conn, total_req, rejected_conn, dev_uptime);
                send_http_response(client_fd, "application/json", out);
            } else {
                send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Dữ liệu metrics không hợp lệ!\"}");
            }
        } else {
            send_http_response(client_fd, "application/json", "{\"ok\":false,\"msg\":\"Không lấy được metrics từ thiết bị!\"}");
        }
    } else {
        send_http_response(client_fd, "text/plain", "404 Not Found");
    }
}

int main(int argc, char *argv[]) {
    int port = DEFAULT_WEB_PORT;
    if (argc >= 2) {
        if (!parse_web_port(argv[1], &port)) {
            fprintf(stderr, "Loi: Cong HTTP khong hop le '%s' (phai trong khoang 1..65535)\n", argv[1]);
            return EXIT_FAILURE;
        }
    }

    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT,  handle_shutdown_signal);
    signal(SIGTERM, handle_shutdown_signal);

    g_web_start_time = time(NULL);
    home_init(&g_app, DB_FILE);

    int server_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server_fd < 0) {
        perror("socket() failed");
        return EXIT_FAILURE;
    }

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons(port);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind() failed");
        close(server_fd);
        return EXIT_FAILURE;
    }

    if (listen(server_fd, 64) < 0) {
        perror("listen() failed");
        close(server_fd);
        return EXIT_FAILURE;
    }

    printf("==============================================================\n");
    printf("   SMART HOME WEB GATEWAY DASHBOARD (IT4062)\n");
    printf("   - App ID       : %s\n", g_app.app_id);
    printf("   - Database     : %s (Dong bo voi user_client CLI)\n", DB_FILE);
    printf("   - Web URL      : http://localhost:%d\n", port);
    printf("==============================================================\n");
    fflush(stdout);

    struct pollfd pfd;
    pfd.fd     = server_fd;
    pfd.events = POLLIN;

    while (g_running) {
        pfd.revents = 0;
        int ret = poll(&pfd, 1, 500);
        if (ret < 0) {
            if (errno == EINTR) continue;
            perror("poll() failed");
            break;
        }
        if (ret == 0 || !(pfd.revents & POLLIN)) {
            continue;
        }

        struct sockaddr_in client_addr;
        socklen_t client_len = sizeof(client_addr);
        int client_fd = accept(server_fd, (struct sockaddr *)&client_addr, &client_len);
        if (client_fd < 0) {
            if (errno == EINTR) continue;
            continue;
        }

        /* Giới hạn timeout 3s để tránh connection treo giữ blocking */
        struct timeval tv;
        tv.tv_sec = 3;
        tv.tv_usec = 0;
        setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));

        handle_http_client(client_fd);
        close(client_fd);
    }

    printf("\n[SHUTDOWN] Web Dashboard da dung an toan.\n");
    close(server_fd);
    return 0;
}
