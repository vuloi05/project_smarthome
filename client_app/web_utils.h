#ifndef WEB_UTILS_H
#define WEB_UTILS_H

#include <stddef.h>

/* Giai ma chuoi URL-encoded (%XX, +) an toan */
void url_decode(char *dst, const char *src, size_t dst_size);

/* Lay gia tri tham so theo khoa tu query string (vd: "id=L01&pass=123456") */
int get_query_param(const char *query, const char *key, char *out, size_t out_size);

/* Thoat ky tu dac biet cho chuoi JSON (", \, \n, \r, \t) */
void json_escape(const char *src, char *dst, size_t dst_size);

/* Kiem tra & chuyen doi so cong HTTP hop le (1..65535) */
int parse_web_port(const char *str, int *out_port);

/* Tach dong yeu cau HTTP dau tien thanh method, path va query string */
int parse_http_request_line(const char *req,
                            char *method, size_t method_size,
                            char *path, size_t path_size,
                            char *query, size_t query_size);

/* Ghep token vao giua lenh dieu khien: "SET_POWER|ON" -> "SET_POWER|<token>|ON" */
int build_device_command_with_token(const char *raw_cmd, const char *token,
                                    char *out_cmd, size_t out_size);

/* Noi chuoi vao bo dem ma khong bao gio tran hoac am kich thuoc */
void safe_append_str(char *buf, size_t buf_size, size_t *offset, const char *text);

/* Gui du `len` byte qua TCP socket (xu ly short write, EINTR, chong SIGPIPE) */
int send_all_bytes(int fd, const char *buf, size_t len);

/* Gui phan hoi HTTP/1.1 200 OK hoan chinh bang send_all_bytes() */
int send_http_response(int client_fd, const char *content_type, const char *body);

#endif /* WEB_UTILS_H */
