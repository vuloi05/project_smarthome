# Hệ Thống Điều Khiển Thiết Bị Điện Thông Minh (IT4062 - Smart Home)

[![Smart Home CI](https://github.com/vuloi05/project_smarthome/actions/workflows/ci.yml/badge.svg)](https://github.com/vuloi05/project_smarthome/actions/workflows/ci.yml)

Đồ án học phần **IT4062 — Thực hành Lập trình mạng** (Trường CNTT&TT - Đại học Bách khoa Hà Nội).  
Đề tài 11: **Xây dựng ứng dụng điều khiển thiết bị điện (Mô phỏng trên Linux C & Phần cứng thực tế ESP32)**.

---

## 1. Cấu trúc Dự án

```text
project_smarthome/
├── .github/
│   └── workflows/
│       └── ci.yml          # GitHub Actions CI: build, unit-test, gcov, E2E & load test
├── common/
│   ├── protocol.h          # Đặc tả giao thức tầng ứng dụng, mã trạng thái, công suất
│   ├── net_utils.h         # Khai báo các hàm xử lý truyền dòng, sinh token, tính điện năng
│   └── net_utils.c         # Cài đặt recv_line(), send_line(), generate_random_hex(), write_log()
├── device_sim/
│   └── device_server.c     # Chương trình mô phỏng Thiết bị trên Linux (dùng poll(), UDP + TCP)
├── client_app/
│   ├── home_manager.h      # Cấu trúc dữ liệu phân cấp: Căn nhà -> Phòng -> Thiết bị
│   ├── home_manager.c      # Các hàm quản lý CRUD, sửa/chuyển phòng & lưu trữ (client_data.db)
│   ├── user_client.c       # Ứng dụng điều khiển cho người dùng (Menu CLI, Quét UDP, Điều khiển TCP)
│   ├── web_utils.h         # Khai báo tiện ích HTTP, URL decode, JSON escape & gửi byte an toàn
│   ├── web_utils.c         # Cài đặt parse HTTP, query param, json_escape(), send_all_bytes()
│   ├── web_dashboard.c     # Cổng Web trung tâm viết bằng C (HTTP Port 8080 -> Giao thức UDP/TCP)
│   └── dashboard.html      # Giao diện Web Dashboard (được nhúng vào bin/dashboard_html.h khi build)
├── esp32_firmware/
│   ├── platformio.ini      # Cấu hình PlatformIO cho mạch DOIT ESP32 DEVKIT V1 (CP2102)
│   └── src/
│       └── main.cpp        # Firmware ESP32 (Chế độ Wi-Fi Kép AP+STA, Web Portal Port 80, UDP 9999, TCP 8001)
├── tests/
│   ├── test_net_utils.c    # Unit Test cho common/net_utils.c
│   ├── test_home_manager.c # Unit Test cho client_app/home_manager.c
│   ├── test_web_utils.c    # Unit Test cho client_app/web_utils.c
│   └── test_device_server.c# Unit Test cho device_sim/device_server.c
├── scripts/
│   ├── run_sim_devices.sh  # Script khởi động/dừng nhanh 3 thiết bị mô phỏng
│   ├── test_protocol.py    # Bộ kiểm thử giao thức mạng tự động (12/12 test cases)
│   ├── test_web_gateway.py # Bộ kiểm thử End-to-End cho Web Gateway (7/7 test cases)
│   └── load_test.py        # Công cụ đo tải & độ trễ đồng thời (Concurrency & Stress Benchmark)
├── Makefile                # Tự động biên dịch, chạy unit test, gcov coverage, E2E & load test
└── README.md               # Tài liệu hướng dẫn sử dụng và đặc tả giao thức
```

---

## 2. Đặc tả Giao thức Tầng Ứng dụng (Custom Protocol)

### 2.1. Giao thức Quét Thiết bị (UDP Broadcast - Cổng `9999`)
- **Client phát quảng bá:** `SCAN_REQ\r\n`
- **Thiết bị phản hồi:** `SCAN_RES|<dev_id>|<type>|<tcp_port>|<dev_name>\r\n`

### 2.2. Giao thức Điều khiển & Xác thực (TCP - Truyền dòng kết thúc bởi `\r\n`)

| Chức năng | Bản tin Yêu cầu từ Client (`\r\n`) | Bản tin Phản hồi từ Thiết bị (`\r\n`) |
| :--- | :--- | :--- |
| **Kiểm tra sống (Healthcheck)** | `PING` | `100\|PONG\|<id>\|<uptime_s>` |
| **Xác thực kết nối** | `AUTH\|<app_id>\|<password>` | `100\|AUTH_OK\|<token>\|<id>\|<type>\|<name>\|<power>\|<watt>`<br/>hoặc `201\|WRONG_PASSWORD` |
| **Đổi mật khẩu** | `PASSWD\|<token>\|<old_pass>\|<new_pass>` | `100\|PASSWD_OK` hoặc `202\|WRONG_OLD_PASSWORD` |
| **Bật / Tắt** | `SET_POWER\|<token>\|<ON/OFF>` | `100\|POWER_OK\|<ON/OFF>\|<watt>` |
| **Hẹn giờ bật/tắt** | `SET_TIMER\|<token>\|<seconds>\|<ON/OFF>` | `100\|TIMER_OK\|<seconds>\|<ON/OFF>` |
| **Tốc độ gió Quạt** | `SET_FAN\|<token>\|<1/2/3>` | `100\|FAN_OK\|<speed>\|<watt>` |
| **Chế độ Điều hòa** | `SET_AC\|<token>\|<COOL/HEAT/DRY>\|<18..30>` | `100\|AC_OK\|<mode>\|<temp>\|<watt>` |
| **Xem thông tin** | `GET_INFO\|<token>` | `100\|INFO\|<id>\|<type>\|<name>\|<power>\|<watt>\|<fan>\|<mode>\|<temp>\|<tmr_rem>\|<tmr_act>\|<day_s>\|<month_s>\|<year_s>\|<wh>` |
| **Thống kê tải server** | `GET_METRICS\|<token>` | `100\|METRICS\|<total_conn>\|<active_conn>\|<peak_conn>\|<total_req>\|<rejected_conn>\|<uptime_s>` |

**Mã lỗi chuẩn của giao thức:**
- `201|WRONG_PASSWORD`: Sai mật khẩu khi xác thực `AUTH`.
- `202|WRONG_OLD_PASSWORD`: Sai mật khẩu cũ khi gọi `PASSWD`.
- `203|UNAUTHORIZED`: Token không hợp lệ hoặc chưa xác thực.
- `204|INVALID_PARAM`: Thiếu hoặc sai định dạng tham số lệnh.
- `205|UNKNOWN_CMD`: Lệnh không tồn tại.

---

## 3. Hướng dẫn Biên dịch và Chạy trên Linux / WSL

### Bước 1: Biên dịch
```bash
cd project_smarthome
make
```
Sau khi biên dịch, `Makefile` sẽ tự sinh `bin/dashboard_html.h` từ `client_app/dashboard.html` để nhúng thẳng giao diện vào binary, đồng thời xuất 3 file thực thi trong thư mục `bin/`:
- `bin/device_server`: Chương trình mô phỏng thiết bị điện.
- `bin/user_client`: Chương trình điều khiển dòng lệnh (CLI) cho người dùng.
- `bin/web_dashboard`: Cổng giao diện Web trung tâm tự chứa HTML (`http://localhost:8080`), dùng chung cơ sở dữ liệu `client_data.db` với CLI.

### Bước 2: Khởi chạy các Thiết bị mô phỏng (Mở các tab Terminal riêng hoặc chạy ngầm)
```bash
# Tab 1: Khởi chạy Bóng đèn phòng khách (TCP Port 8001, mật khẩu: 123456)
./bin/device_server LIGHT01 LIGHT 8001 123456 Den_Phong_Khach

# Tab 2: Khởi chạy Quạt điện phòng ngủ (TCP Port 8002, mật khẩu: 123456)
./bin/device_server FAN01 FAN 8002 123456 Quat_Phong_Ngu

# Tab 3: Khởi chạy Điều hòa phòng khách (TCP Port 8003, mật khẩu: 123456)
./bin/device_server AC01 AC 8003 123456 Dieu_Hoa_Phong_Khach
```

Hoặc khởi chạy / dừng nhanh cả 3 thiết bị mô phỏng bằng script tiện ích:
```bash
./scripts/run_sim_devices.sh start    # Khởi động cả 3 thiết bị chạy ngầm
./scripts/run_sim_devices.sh status   # Kiểm tra trạng thái các thiết bị
./scripts/run_sim_devices.sh stop     # Dừng an toàn bằng SIGTERM
```

### Bước 3: Điều khiển qua Giao diện Dòng lệnh (CLI) hoặc Giao diện Web Trung tâm
- **Cách 1 — Chạy ứng dụng CLI:**
  ```bash
  ./bin/user_client
  ```
  1. Chọn **`4. Quét tìm thiết bị trên mạng`** → Nhấn `Enter` để tự động tìm toàn bộ các thiết bị đang chạy và chọn thêm một hoặc nhiều thiết bị vào Phòng.
  2. Hỗ trợ sửa thông tin / chuyển phòng cho thiết bị đã lưu, và hiển thị tổng giờ hoạt động theo dạng thập phân.
  3. Chọn **`5. Kết nối & Điều khiển Thiết bị`** → Nhập mã thiết bị (VD: `LIGHT01`, `FAN01`, `AC01` hoặc `ESP32_DEV01`) và nhập mật khẩu `123456`.

- **Cách 2 — Chạy Cổng Giao diện Web Trung tâm (Web Gateway Dashboard):**
  ```bash
  ./bin/web_dashboard 8080
  ```
  Mở trình duyệt truy cập **`http://localhost:8080`**. Giao diện nền sáng gọn gàng gồm dải tổng hợp công suất/điện năng, tab lọc theo phòng, thẻ điều khiển thiết bị theo thời gian thực (công tắc nguồn, mức quạt, chế độ/nhiệt độ điều hòa, hẹn giờ, thống kê, đổi mật khẩu) cùng drawer **Quét thiết bị** và **Nhà & Phòng**. Các nhóm HTTP endpoint chính: `/`, `/api/health`, `/api/state`, `/api/scan`, `/api/house/*`, `/api/room/*`, `/api/device/*`.

---

## 4. Hướng dẫn Nạp Firmware lên Mạch Phần cứng ESP32 (PlatformIO)

### Phần cứng & Tính năng nổi bật
- Bo mạch: **DOIT ESP32 DEVKIT V1** / **NodeMCU-32S** (Chip `ESP-WROOM-32`, giao tiếp USB-UART `CP2102`).
- **Chế độ Wi-Fi Kép (`WIFI_AP_STA`)**:
  1. **Tự phát sóng Wi-Fi riêng (SoftAP)**: Tên Wi-Fi `SmartHome_<ID>` (VD: `SmartHome_ESP32_DEV01`), mật khẩu `12345678`, địa chỉ IP cố định **`192.168.4.1`**. Giúp điện thoại và laptop kết nối trực tiếp vào mạch ESP32 ở trên lớp học mà không cần cục phát Router!
  2. **Kết nối đồng thời vào Wi-Fi Router (Station)**: Hoạt động song song trong mạng LAN gia đình.
- **Tích hợp đồng thời 3 dịch vụ mạng trên mạch ESP32**:
  - **UDP Port `9999`**: Phản hồi bản tin quét thiết bị `SCAN_REQ` từ ứng dụng C (`user_client` & `web_dashboard`).
  - **TCP Port `8001`**: Xử lý truyền dòng xác thực Token và các lệnh điều khiển từ ứng dụng C.
  - **HTTP Web Portal (Port `80` - `http://192.168.4.1`)**: Giao diện Web nhúng trực tiếp trên chip ESP32 cho phép điện thoại/máy tính điều khiển và cấu hình Wi-Fi/Vai trò thiết bị ngay trên trình duyệt.
- **Đèn LED tích hợp (`GPIO 2`)**: Sáng/tắt theo lệnh Bật/Tắt và thay đổi độ sáng PWM theo tốc độ gió quạt (Mức 1, 2, 3) hoặc công suất điều hòa.
- **Nút nhấn vật lý `BOOT` (`GPIO 0`)**: Bấm trực tiếp nút `BOOT` trên mạch để đảo trạng thái Bật/Tắt tại chỗ.

### Cách nạp và cấu hình Wi-Fi nhanh
1. Mở thư mục `project_smarthome/esp32_firmware` trong **VS Code (PlatformIO)**.
2. Cắm cáp USB kết nối mạch ESP32 vào máy tính, bấm **PlatformIO: Upload** và mở **Serial Monitor (115200 baud)**.
3. Trong cửa sổ Serial Monitor, bạn có thể đổi tên Wi-Fi hoặc đổi loại thiết bị bất kỳ lúc nào mà **không cần nạp lại code**:
   - Đổi Wi-Fi:
     ```text
     WIFI|Ten_WiFi_Cua_Ban|Mat_Khau_WiFi
     ```
   - Đổi vai trò thiết bị (Bóng đèn / Quạt / Điều hòa):
     ```text
     TYPE|LIGHT|ESP32_LIGHT|Den_Ban_ESP32
     TYPE|FAN|ESP32_FAN|Quat_ESP32
     TYPE|AC|ESP32_AC|Dieu_Hoa_ESP32
     ```
   - Xem địa chỉ IP hiện tại của mạch ESP32:
     ```text
     STATUS
     ```
4. Khi mạch ESP32 đã kết nối Wi-Fi và in ra địa chỉ IP (ví dụ `192.168.1.50`), trong chương trình `./bin/user_client`, bạn vào mục **`4. Quét tìm thiết bị`** và nhập địa chỉ IP `192.168.1.50` (hoặc địa chỉ Broadcast của mạng Wi-Fi như `192.168.1.255`), ứng dụng sẽ phát hiện ra ngay mạch ESP32 và điều khiển phần cứng theo thời gian thực!

---

## 5. Kiểm thử Tự động, Unit Test & Code Coverage (CI/CD)

Hệ thống tích hợp sẵn **4 bộ Unit Test C** (kèm đo độ phủ bằng `gcov`), **bộ kiểm thử giao thức Python** (`scripts/test_protocol.py`), **kiểm thử End-to-End Web Gateway** (`scripts/test_web_gateway.py`) và luồng GitHub Actions CI (`.github/workflows/ci.yml`).

### Chạy test tự động với Makefile
```bash
# Chạy toàn bộ: Unit Test C + Protocol Test + Web Gateway E2E + Load Benchmark
make check

# Hoặc chạy riêng từng phần:
make unit-test   # Chạy 4 bộ C Unit Tests (net_utils, home_manager, web_utils, device_server)
make coverage    # Đo độ phủ dòng (gcov) cho cả 4 module C cốt lõi
make test        # Chạy bộ kiểm thử giao thức mạng (scripts/test_protocol.py)
make web-test    # Chạy bộ kiểm thử E2E Web Gateway (scripts/test_web_gateway.py)
make bench       # Chạy kiểm thử chịu tải & đo độ trễ (scripts/load_test.py)
```

### Kết quả Unit Test & Code Coverage (`gcov`)
| Module | Unit Test Assertions | Kết quả | Độ phủ dòng (`gcov`) |
| :--- | :---: | :---: | :---: |
| `common/net_utils.c` | `182` | `0 failed` | `96.00%` (`150` dòng) |
| `client_app/home_manager.c` | `320` | `0 failed` | `100.00%` (`305` dòng) |
| `client_app/web_utils.c` | `88` | `0 failed` | `100.00%` (`144` dòng) |
| `device_sim/device_server.c` | `399` | `0 failed` | `97.07%` (`273` dòng) |
| **Tổng cộng** | **`989`** | **`0 failed`** | **`98.39%` (`872` dòng)** |

### Các luồng kiểm thử tích hợp tự động
- **Protocol Test (`scripts/test_protocol.py` — `12/12` PASS):** Tự động khởi chạy thiết bị mô phỏng và kiểm tra đầy đủ:
  - **UDP Broadcast Discovery**: `SCAN_REQ` → `SCAN_RES`.
  - **TCP Healthcheck**: `PING` → `100|PONG`.
  - **TCP Authentication**: Kiểm tra mã `201|WRONG_PASSWORD` và xác thực đúng mật khẩu `100|AUTH_OK` cấp Token.
  - **Bảo mật & Phân quyền**: Từ chối lệnh khi Token sai/chưa xác thực (`203|UNAUTHORIZED`).
  - **Điều khiển & Giám sát**: `SET_POWER` (ON/OFF), `GET_INFO`, `GET_METRICS`, đặt/hủy hẹn giờ `SET_TIMER`.
  - **Đổi mật khẩu**: `PASSWD` sai mật khẩu cũ (`202`) và đổi hợp lệ (`100`).
  - **Xử lý lỗi**: Tham số sai (`204|INVALID_PARAM`) và lệnh không tồn tại (`205|UNKNOWN_CMD`).
- **Web Gateway E2E Test (`scripts/test_web_gateway.py` — `7/7` PASS):** Kiểm thử đầu-cuối HTTP tới `bin/web_dashboard` (trang `/`, `/api/health`, `/api/house/add`, `/api/room/add`, `/api/state`, `/api/device/add`, `/api/device/auth`, `/api/device/cmd`, `/api/device/metrics` và phản hồi fallback `404 Not Found`).

### Kiểm thử giao thức với thiết bị đang chạy độc lập
```bash
python3 scripts/test_protocol.py --host 127.0.0.1 --port 8001 --password 123456
```

---

## 6. Đo đạc Hiệu năng & Kiểm thử Chịu tải (Concurrency & Load Testing)

Dự án cung cấp công cụ benchmark chuyên nghiệp `scripts/load_test.py` nhằm đo đạc khả năng chịu tải, giới hạn kết nối đồng thời và độ trễ phản hồi của thiết bị.

### Khả năng chịu tải của hệ thống:
- **I/O Multiplexing bằng `poll()`**: Hỗ trợ đồng thời lên tới `256` kết nối Client (`MAX_CLIENTS = 256`, TCP listen backlog `128`).
- **Phiên xác thực động (LRU Session Management)**: Tự động quản lý tới `256` phiên token, áp dụng cơ chế thu hồi phiên nhàn rỗi lâu nhất (LRU eviction) khi đạt ngưỡng.
- **Bảo vệ chống nghẽn Socket Timeout**: Tự động áp dụng `SO_RCVTIMEO` (5s) nhằm giải phóng các socket treo/slowloris.
- **Giám sát tải thời gian thực**: Hỗ trợ lệnh `GET_METRICS|<token>` cho phép trích xuất số kết nối cao điểm, tổng requests đã phục vụ và số kết nối bị từ chối do quá tải.

### Chạy benchmark chịu tải với Makefile
```bash
make bench
```
Mặc định khởi chạy 30 workers đồng thời thực hiện 300 requests hỗn hợp (`mixed`: AUTH, GET_INFO, SET_POWER, GET_METRICS) và xuất biểu đồ phân bố độ trễ (Latency Distribution Histogram).

### Kết quả đo tham khảo (`make bench`, `-c 30 -n 300`)
| Chỉ số | Giá trị đo được |
| :--- | :--- |
| Tổng số requests / Thành công | `300 / 300` (`100.00%`) |
| Kết nối bị từ chối (Drop) | `0` (kết nối cao điểm `24`) |
| Thông lượng (Throughput) | `~22,308 requests/sec` |
| Độ trễ trung bình (Mean) / Trung vị (P50) | `0.54 ms` / `0.47 ms` |
| Độ trễ P95 / P99 / Max | `1.09 ms` / `1.70 ms` / `2.08 ms` |

### Chạy benchmark tùy chỉnh với script Python
```bash
# Kiểm thử với 50 client đồng thời, 500 requests
python3 scripts/load_test.py --spawn-device -c 50 -n 500

# Kiểm thử kịch bản chuyên đọc (Read-heavy) với 100 client
python3 scripts/load_test.py --spawn-device -c 100 -n 1000 --scenario read

# Kiểm thử trên thiết bị đang chạy và xuất kết quả ra file JSON
python3 scripts/load_test.py --host 127.0.0.1 --port 8001 -c 30 -n 300 --json-out report.json
```

