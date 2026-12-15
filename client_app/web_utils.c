#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "web_utils.h"

void url_decode(char *dst, const char *src, size_t dst_size) {
    if (dst == NULL || dst_size == 0) return;
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }

    size_t di = 0;
    for (size_t si = 0; src[si] != '\0' && di + 1 < dst_size; si++) {
        if (src[si] == '+') {
            dst[di++] = ' ';
        } else if (src[si] == '%' &&
                   isxdigit((unsigned char)src[si + 1]) &&
                   isxdigit((unsigned char)src[si + 2])) {
            char hex[3] = { src[si + 1], src[si + 2], '\0' };
            dst[di++] = (char)strtol(hex, NULL, 16);
            si += 2;
        } else {
            dst[di++] = src[si];
        }
    }
    dst[di] = '\0';
}

int get_query_param(const char *query, const char *key, char *out, size_t out_size) {
    if (out == NULL || out_size == 0) return 0;
    out[0] = '\0';
    if (query == NULL || key == NULL || key[0] == '\0') return 0;

    char buf[1024];
    strncpy(buf, query, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    size_t key_len = strlen(key);
    char *saveptr = NULL;
    char *pair = strtok_r(buf, "&", &saveptr);
    while (pair != NULL) {
        if (strncmp(pair, key, key_len) == 0 && pair[key_len] == '=') {
            url_decode(out, pair + key_len + 1, out_size);
            return 1;
        }
        pair = strtok_r(NULL, "&", &saveptr);
    }
    return 0;
}

void json_escape(const char *src, char *dst, size_t dst_size) {
    if (dst == NULL || dst_size == 0) return;
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }

    size_t di = 0;
    for (size_t si = 0; src[si] != '\0' && di + 1 < dst_size; si++) {
        unsigned char ch = (unsigned char)src[si];
        if (ch == '"' || ch == '\\') {
            if (di + 2 >= dst_size) break;
            dst[di++] = '\\';
            dst[di++] = (char)ch;
        } else if (ch == '\n') {
            if (di + 2 >= dst_size) break;
            dst[di++] = '\\';
            dst[di++] = 'n';
        } else if (ch == '\r') {
            if (di + 2 >= dst_size) break;
            dst[di++] = '\\';
            dst[di++] = 'r';
        } else if (ch == '\t') {
            if (di + 2 >= dst_size) break;
            dst[di++] = '\\';
            dst[di++] = 't';
        } else if (ch >= 32) {
            dst[di++] = (char)ch;
        }
    }
    dst[di] = '\0';
}

int parse_web_port(const char *str, int *out_port) {
    if (str == NULL || str[0] == '\0' || out_port == NULL) return 0;
    if (str[0] == ' ' || str[0] == '\t' || str[0] == '+') return 0;

    char *endptr = NULL;
    errno = 0;
    long val = strtol(str, &endptr, 10);
    if (errno != 0 || endptr == str || *endptr != '\0') return 0;
    if (val < 1 || val > 65535) return 0;

    *out_port = (int)val;
    return 1;
}

int parse_http_request_line(const char *req,
                            char *method, size_t method_size,
                            char *path, size_t path_size,
                            char *query, size_t query_size) {
    if (req == NULL || method == NULL || path == NULL || query == NULL ||
        method_size == 0 || path_size == 0 || query_size == 0) {
        return 0;
    }

    method[0] = '\0';
    path[0]   = '\0';
    query[0]  = '\0';

    /* Doc dong dau tien, tach method va uri theo khoang trang that su */
    const char *p = req;
    while (*p == ' ' || *p == '\t') p++;
    const char *m_start = p;
    while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    size_t m_len = (size_t)(p - m_start);
    if (m_len == 0 || m_len >= method_size) return 0;

    if (*p != ' ' && *p != '\t') return 0;
    while (*p == ' ' || *p == '\t') p++;

    const char *u_start = p;
    while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    size_t u_len = (size_t)(p - u_start);
    if (u_len == 0 || u_len >= 1024) return 0;

    memcpy(method, m_start, m_len);
    method[m_len] = '\0';

    char raw_uri[1024];
    memcpy(raw_uri, u_start, u_len);
    raw_uri[u_len] = '\0';

    char *qmark = strchr(raw_uri, '?');
    if (qmark != NULL) {
        *qmark = '\0';
        strncpy(query, qmark + 1, query_size - 1);
        query[query_size - 1] = '\0';
    }

    strncpy(path, raw_uri, path_size - 1);
    path[path_size - 1] = '\0';
    return 1;
}

int build_device_command_with_token(const char *raw_cmd, const char *token,
                                    char *out_cmd, size_t out_size) {
    if (raw_cmd == NULL || token == NULL || out_cmd == NULL || out_size == 0) return 0;
    out_cmd[0] = '\0';
    if (raw_cmd[0] == '\0' || token[0] == '\0') return 0;

    /* Chan ky tu xuong dong de tranh tiem lenh TCP (CRLF injection) */
    for (const char *p = raw_cmd; *p != '\0'; p++) {
        if (*p == '\r' || *p == '\n') return 0;
    }
    for (const char *p = token; *p != '\0'; p++) {
        if (*p == '\r' || *p == '\n' || *p == '|') return 0;
    }

    const char *bar = strchr(raw_cmd, '|');
    if (bar == NULL || bar == raw_cmd || *(bar + 1) == '\0') {
        return 0;
    }

    size_t cmd_len = (size_t)(bar - raw_cmd);
    int n = snprintf(out_cmd, out_size, "%.*s|%s|%s",
                     (int)cmd_len, raw_cmd, token, bar + 1);
    if (n < 0 || (size_t)n >= out_size) {
        out_cmd[0] = '\0';
        return 0;
    }
    return 1;
}

void safe_append_str(char *buf, size_t buf_size, size_t *offset, const char *text) {
    if (buf == NULL || offset == NULL || text == NULL || buf_size == 0) return;
    if (*offset >= buf_size - 1) return;

    int written = snprintf(buf + *offset, buf_size - *offset, "%s", text);
    if (written < 0) return;
    if ((size_t)written >= buf_size - *offset) {
        *offset = buf_size - 1;
    } else {
        *offset += (size_t)written;
    }
}

int send_all_bytes(int fd, const char *buf, size_t len) {
    if (fd < 0 || (buf == NULL && len > 0)) return -1;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

int send_http_response(int client_fd, const char *content_type, const char *body) {
    if (client_fd < 0 || content_type == NULL || body == NULL) return -1;

    char header[512];
    size_t body_len = strlen(body);
    int hlen = snprintf(header, sizeof(header),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: %s; charset=utf-8\r\n"
        "Content-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Connection: close\r\n\r\n",
        content_type, body_len);
    if (hlen < 0 || (size_t)hlen >= sizeof(header)) return -1;

    if (send_all_bytes(client_fd, header, (size_t)hlen) < 0) return -1;
    if (body_len > 0 && send_all_bytes(client_fd, body, body_len) < 0) return -1;
    return 0;
}
