CC      = gcc
CFLAGS  = -Wall -Wextra -g -Icommon
BIN_DIR = bin
COV_DIR = $(BIN_DIR)/cov

COMMON_SRC = common/net_utils.c
DEVICE_SRC = device_sim/device_server.c
CLIENT_SRC = client_app/user_client.c client_app/home_manager.c
WEB_SRC    = client_app/web_dashboard.c client_app/web_utils.c client_app/home_manager.c

all: $(BIN_DIR)/device_server $(BIN_DIR)/user_client $(BIN_DIR)/web_dashboard

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

$(BIN_DIR)/device_server: $(DEVICE_SRC) $(COMMON_SRC) | $(BIN_DIR)
	$(CC) $(CFLAGS) $(DEVICE_SRC) $(COMMON_SRC) -o $(BIN_DIR)/device_server

$(BIN_DIR)/user_client: $(CLIENT_SRC) $(COMMON_SRC) | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CLIENT_SRC) $(COMMON_SRC) -o $(BIN_DIR)/user_client

$(BIN_DIR)/dashboard_html.h: client_app/dashboard.html | $(BIN_DIR)
	python3 -c 'import pathlib; data = pathlib.Path("client_app/dashboard.html").read_bytes() + b"\x00"; hex_bytes = ",".join(f"0x{b:02x}" for b in data); pathlib.Path("$(BIN_DIR)/dashboard_html.h").write_text(f"static const char DASHBOARD_HTML[] = {{{hex_bytes}}};\n")'

$(BIN_DIR)/web_dashboard: $(WEB_SRC) $(COMMON_SRC) $(BIN_DIR)/dashboard_html.h | $(BIN_DIR)
	$(CC) $(CFLAGS) -I$(BIN_DIR) $(WEB_SRC) $(COMMON_SRC) -o $(BIN_DIR)/web_dashboard

$(BIN_DIR)/test_net_utils: tests/test_net_utils.c $(COMMON_SRC) | $(BIN_DIR)
	$(CC) $(CFLAGS) tests/test_net_utils.c $(COMMON_SRC) -o $(BIN_DIR)/test_net_utils -lm

$(BIN_DIR)/test_home_manager: tests/test_home_manager.c client_app/home_manager.c $(COMMON_SRC) | $(BIN_DIR)
	$(CC) $(CFLAGS) -Iclient_app tests/test_home_manager.c client_app/home_manager.c $(COMMON_SRC) -o $(BIN_DIR)/test_home_manager

$(BIN_DIR)/test_web_utils: tests/test_web_utils.c client_app/web_utils.c | $(BIN_DIR)
	$(CC) $(CFLAGS) -Iclient_app tests/test_web_utils.c client_app/web_utils.c -o $(BIN_DIR)/test_web_utils

$(BIN_DIR)/test_device_server: tests/test_device_server.c $(DEVICE_SRC) $(COMMON_SRC) | $(BIN_DIR)
	$(CC) $(CFLAGS) -DDEVICE_SERVER_UNIT_TEST tests/test_device_server.c $(DEVICE_SRC) $(COMMON_SRC) -o $(BIN_DIR)/test_device_server -lm

unit-test: $(BIN_DIR)/test_net_utils $(BIN_DIR)/test_home_manager $(BIN_DIR)/test_web_utils $(BIN_DIR)/test_device_server
	./$(BIN_DIR)/test_net_utils
	./$(BIN_DIR)/test_home_manager
	./$(BIN_DIR)/test_web_utils
	./$(BIN_DIR)/test_device_server

coverage: $(COMMON_SRC) client_app/home_manager.c client_app/web_utils.c $(DEVICE_SRC) tests/test_net_utils.c tests/test_home_manager.c tests/test_web_utils.c tests/test_device_server.c | $(BIN_DIR)
	mkdir -p $(COV_DIR)
	rm -f $(COV_DIR)/*.gcno $(COV_DIR)/*.gcda $(COV_DIR)/*.gcov *.gcov
	$(CC) $(CFLAGS) --coverage -c $(COMMON_SRC) -o $(COV_DIR)/net_utils.o
	$(CC) $(CFLAGS) --coverage -c client_app/home_manager.c -o $(COV_DIR)/home_manager.o
	$(CC) $(CFLAGS) --coverage -c client_app/web_utils.c -o $(COV_DIR)/web_utils.o
	$(CC) $(CFLAGS) -DDEVICE_SERVER_UNIT_TEST --coverage -c $(DEVICE_SRC) -o $(COV_DIR)/device_server.o
	$(CC) $(CFLAGS) --coverage -c tests/test_net_utils.c -o $(COV_DIR)/test_net_utils.o
	$(CC) $(CFLAGS) -Iclient_app --coverage -c tests/test_home_manager.c -o $(COV_DIR)/test_home_manager.o
	$(CC) $(CFLAGS) -Iclient_app --coverage -c tests/test_web_utils.c -o $(COV_DIR)/test_web_utils.o
	$(CC) $(CFLAGS) --coverage -c tests/test_device_server.c -o $(COV_DIR)/test_device_server.o
	$(CC) $(CFLAGS) --coverage $(COV_DIR)/net_utils.o $(COV_DIR)/test_net_utils.o -o $(COV_DIR)/test_net_utils_cov -lm
	$(CC) $(CFLAGS) --coverage $(COV_DIR)/home_manager.o $(COV_DIR)/net_utils.o $(COV_DIR)/test_home_manager.o -o $(COV_DIR)/test_home_manager_cov
	$(CC) $(CFLAGS) --coverage $(COV_DIR)/web_utils.o $(COV_DIR)/test_web_utils.o -o $(COV_DIR)/test_web_utils_cov
	$(CC) $(CFLAGS) --coverage $(COV_DIR)/device_server.o $(COV_DIR)/net_utils.o $(COV_DIR)/test_device_server.o -o $(COV_DIR)/test_device_server_cov -lm
	./$(COV_DIR)/test_net_utils_cov
	./$(COV_DIR)/test_home_manager_cov
	./$(COV_DIR)/test_web_utils_cov
	./$(COV_DIR)/test_device_server_cov
	gcov -o $(COV_DIR) $(COMMON_SRC) client_app/home_manager.c client_app/web_utils.c $(DEVICE_SRC)
	mv -f *.gcov $(COV_DIR)/

test: all
	python3 scripts/test_protocol.py --spawn-device

web-test: all
	python3 scripts/test_web_gateway.py

bench: all
	python3 scripts/load_test.py --spawn-device -c 30 -n 300

load-test: bench

check: unit-test test web-test bench

clean:
	rm -rf $(BIN_DIR) device_sim/device_server *.log client_data.db *.gcda *.gcno *.gcov

.PHONY: all clean test web-test bench load-test unit-test coverage check
