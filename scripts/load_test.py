#!/usr/bin/env python3
"""
Công cụ Kiểm thử Chịu tải và Đo đạc Hiệu năng Hệ thống Smart Home (IT4062)
Stress Testing & Concurrency Benchmark Tool
Không phụ thuộc thư viện ngoài (sử dụng Python Standard Library).
"""

import sys
import time
import socket
import argparse
import subprocess
import os
import signal
import json
import statistics
import threading
from concurrent.futures import ThreadPoolExecutor, as_completed

class Colors:
    GREEN = "\033[92m"
    RED = "\033[91m"
    YELLOW = "\033[93m"
    BLUE = "\033[94m"
    CYAN = "\033[96m"
    BOLD = "\033[1m"
    RESET = "\033[0m"

def send_recv_line(sock, msg_str, timeout=5.0):
    sock.settimeout(timeout)
    sock.sendall((msg_str + "\r\n").encode("utf-8"))
    data = b""
    while b"\r\n" not in data:
        chunk = sock.recv(1024)
        if not chunk:
            break
        data += chunk
    return data.decode("utf-8", errors="ignore").strip()

def worker_task(worker_id, host, port, password, scenario, requests_per_worker, barrier=None):
    latencies = []
    successes = 0
    errors = 0
    app_id = f"LOAD_{worker_id:04d}"

    try:
        if barrier is not None:
            barrier.wait(timeout=10.0)

        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        sock.settimeout(5.0)
        sock.connect((host, port))

        # 1. Xác thực AUTH
        t0 = time.perf_counter()
        auth_resp = send_recv_line(sock, f"AUTH|{app_id}|{password}")
        t1 = time.perf_counter()
        latencies.append((t1 - t0) * 1000.0)

        parts = auth_resp.split("|")
        if len(parts) < 3 or parts[0] != "100":
            errors += 1
            sock.close()
            return latencies, successes, errors + (requests_per_worker - 1)
        
        token = parts[2]
        successes += 1

        # 2. Thực hiện các request theo kịch bản
        for req_idx in range(requests_per_worker - 1):
            if scenario == "read":
                cmd = f"GET_INFO|{token}"
            elif scenario == "write":
                state = "ON" if req_idx % 2 == 0 else "OFF"
                cmd = f"SET_POWER|{token}|{state}"
            elif scenario == "auth":
                cmd = f"AUTH|{app_id}|{password}"
            else:  # "mixed"
                mod = req_idx % 4
                if mod == 0:
                    cmd = f"GET_INFO|{token}"
                elif mod == 1:
                    cmd = f"SET_POWER|{token}|ON"
                elif mod == 2:
                    cmd = f"SET_POWER|{token}|OFF"
                else:
                    cmd = f"GET_METRICS|{token}"

            t_start = time.perf_counter()
            try:
                resp = send_recv_line(sock, cmd)
                t_end = time.perf_counter()
                latencies.append((t_end - t_start) * 1000.0)
                if resp.startswith("100|"):
                    successes += 1
                else:
                    errors += 1
            except Exception:
                errors += 1

        sock.close()
    except Exception as e:
        errors += requests_per_worker

    return latencies, successes, errors

def print_histogram(latencies, bins=10):
    if not latencies:
        return
    min_v = min(latencies)
    max_v = max(latencies)
    if min_v == max_v:
        print(f"  {min_v:.2f} ms: [####################] {len(latencies)}")
        return

    bin_width = (max_v - min_v) / bins
    counts = [0] * bins

    for lat in latencies:
        idx = int((lat - min_v) / bin_width)
        if idx >= bins:
            idx = bins - 1
        counts[idx] += 1

    max_count = max(counts) if counts else 1
    print(f"\n{Colors.BOLD}--- Phân bố độ trễ (Latency Distribution) ---{Colors.RESET}")
    for i in range(bins):
        low = min_v + i * bin_width
        high = low + bin_width
        bar_len = int((counts[i] / max_count) * 30)
        bar = "#" * bar_len
        print(f"  [{low:6.2f} - {high:6.2f} ms] : {bar:<30} ({counts[i]:4d} reqs)")

def run_load_test(host, port, password, concurrency, total_requests, scenario, burst_mode=False):
    print(f"\n{Colors.CYAN}{Colors.BOLD}==================================================================={Colors.RESET}")
    print(f"{Colors.BOLD}      SMART HOME LOAD & STRESS TEST BENCHMARK TOOL{Colors.RESET}")
    print(f"{Colors.CYAN}{Colors.BOLD}==================================================================={Colors.RESET}")
    print(f"  Target Server       : {Colors.YELLOW}{host}:{port}{Colors.RESET}")
    print(f"  Concurrency Level   : {Colors.YELLOW}{concurrency} concurrent workers{Colors.RESET}")
    print(f"  Total Requests      : {Colors.YELLOW}{total_requests}{Colors.RESET}")
    print(f"  Test Scenario       : {Colors.YELLOW}{scenario}{Colors.RESET}")
    print(f"  Burst Connection    : {Colors.YELLOW}{'YES (Khởi tạo kết nối đồng thời)' if burst_mode else 'NO'}{Colors.RESET}")
    print(f"{Colors.CYAN}-------------------------------------------------------------------{Colors.RESET}")

    requests_per_worker = max(1, total_requests // concurrency)
    adjusted_total = requests_per_worker * concurrency

    print(f"[*] Đang khởi chạy {concurrency} workers (mỗi worker thực hiện {requests_per_worker} requests)...")

    all_latencies = []
    total_successes = 0
    total_errors = 0

    bench_start = time.perf_counter()
    barrier = threading.Barrier(concurrency) if burst_mode else None

    with ThreadPoolExecutor(max_workers=concurrency) as executor:
        futures = [
            executor.submit(worker_task, wid, host, port, password, scenario, requests_per_worker, barrier)
            for wid in range(concurrency)
        ]

        for fut in as_completed(futures):
            lats, succ, err = fut.result()
            all_latencies.extend(lats)
            total_successes += succ
            total_errors += err

    bench_end = time.perf_counter()
    duration = bench_end - bench_start
    rps = adjusted_total / duration if duration > 0 else 0

    # Lấy thông tin thống kê trực tiếp từ Server metrics (nếu có)
    server_stats = None
    try:
        diag_sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        diag_sock.settimeout(2.0)
        diag_sock.connect((host, port))
        auth_r = send_recv_line(diag_sock, f"AUTH|DIAG_APP|{password}")
        token = auth_r.split("|")[2]
        met_r = send_recv_line(diag_sock, f"GET_METRICS|{token}")
        diag_sock.close()
        parts = met_r.split("|")
        if len(parts) >= 8 and parts[0] == "100":
            server_stats = {
                "total_connections": int(parts[2]),
                "active_connections": int(parts[3]),
                "peak_connections": int(parts[4]),
                "total_requests": int(parts[5]),
                "rejected_connections": int(parts[6]),
                "uptime_seconds": int(parts[7]),
            }
    except Exception:
        pass

    # Tính toán các chỉ số độ trễ
    all_latencies.sort()
    n = len(all_latencies)
    if n > 0:
        lat_min = min(all_latencies)
        lat_max = max(all_latencies)
        lat_mean = statistics.mean(all_latencies)
        lat_p50 = statistics.median(all_latencies)
        lat_p90 = all_latencies[int(n * 0.90)]
        lat_p95 = all_latencies[int(n * 0.95)]
        lat_p99 = all_latencies[int(n * 0.99)]
    else:
        lat_min = lat_max = lat_mean = lat_p50 = lat_p90 = lat_p95 = lat_p99 = 0.0

    success_rate = (total_successes / adjusted_total * 100.0) if adjusted_total > 0 else 0.0

    print(f"\n{Colors.BOLD}--- BÁO CÁO KẾT QUẢ ĐO ĐẠC HIỆU NĂNG CHỊU TẢI ---{Colors.RESET}")
    print(f"  Thời gian hoàn thành : {Colors.BOLD}{duration:.3f} s{Colors.RESET}")
    print(f"  Tổng số requests     : {adjusted_total}")
    print(f"  Requests thành công  : {Colors.GREEN}{total_successes}{Colors.RESET}")
    print(f"  Requests thất bại    : {Colors.RED if total_errors > 0 else Colors.GREEN}{total_errors}{Colors.RESET}")
    print(f"  Tỷ lệ thành công     : {Colors.GREEN if success_rate >= 99.0 else Colors.RED}{success_rate:.2f}%{Colors.RESET}")
    print(f"  Throughput (Tải)     : {Colors.GREEN}{Colors.BOLD}{rps:.2f} requests/sec{Colors.RESET}")

    print(f"\n{Colors.BOLD}--- Thống kê Độ trễ (Latency Metrics) ---{Colors.RESET}")
    print(f"  Min Latency          : {lat_min:.2f} ms")
    print(f"  Mean Latency         : {lat_mean:.2f} ms")
    print(f"  Median (P50)         : {lat_p50:.2f} ms")
    print(f"  P90 Latency          : {lat_p90:.2f} ms")
    print(f"  P95 Latency          : {lat_p95:.2f} ms")
    print(f"  P99 Latency          : {lat_p99:.2f} ms")
    print(f"  Max Latency          : {lat_max:.2f} ms")

    if server_stats:
        print(f"\n{Colors.BOLD}--- Thống kê từ Server (Internal Server Metrics) ---{Colors.RESET}")
        print(f"  Tổng kết nối đã xử lý: {server_stats['total_connections']}")
        print(f"  Kết nối cao điểm     : {Colors.YELLOW}{server_stats['peak_connections']}{Colors.RESET}")
        print(f"  Kết nối từ chối (Drop): {Colors.RED if server_stats['rejected_connections'] > 0 else Colors.GREEN}{server_stats['rejected_connections']}{Colors.RESET}")
        print(f"  Tổng requests server : {server_stats['total_requests']}")
        print(f"  Thời gian chạy server: {server_stats['uptime_seconds']}s")

    print_histogram(all_latencies)

    print(f"\n{Colors.CYAN}{Colors.BOLD}==================================================================={Colors.RESET}")
    passed = (success_rate >= 99.0) and (total_errors == 0)
    if passed:
        print(f"  {Colors.GREEN}{Colors.BOLD}ĐÁNH GIÁ CHỊU TẢI: [PASSED] - Hệ thống chịu tải xuất sắc!{Colors.RESET}")
    else:
        print(f"  {Colors.RED}{Colors.BOLD}ĐÁNH GIÁ CHỊU TẢI: [FAILED/DEGRADED] - Phát hiện lỗi/nghẽn khi chịu tải!{Colors.RESET}")
    print(f"{Colors.CYAN}{Colors.BOLD}==================================================================={Colors.RESET}\n")

    return {
        "duration_seconds": duration,
        "concurrency": concurrency,
        "total_requests": adjusted_total,
        "success_count": total_successes,
        "error_count": total_errors,
        "success_rate_percent": success_rate,
        "requests_per_second": rps,
        "latency_min_ms": lat_min,
        "latency_mean_ms": lat_mean,
        "latency_p50_ms": lat_p50,
        "latency_p90_ms": lat_p90,
        "latency_p95_ms": lat_p95,
        "latency_p99_ms": lat_p99,
        "latency_max_ms": lat_max,
        "server_stats": server_stats,
        "passed": passed
    }

def main():
    parser = argparse.ArgumentParser(description="Smart Home Concurrency & Load Testing Tool")
    parser.add_argument("--host", default="127.0.0.1", help="Địa chỉ IP server (mặc định: 127.0.0.1)")
    parser.add_argument("--port", "-p", type=int, default=8001, help="Cổng TCP thiết bị (mặc định: 8001)")
    parser.add_argument("--password", default="123456", help="Mật khẩu thiết bị (mặc định: 123456)")
    parser.add_argument("--concurrency", "-c", type=int, default=20, help="Số client đồng thời (mặc định: 20)")
    parser.add_argument("--requests", "-n", type=int, default=200, help="Tổng số request (mặc định: 200)")
    parser.add_argument("--scenario", choices=["mixed", "read", "write", "auth"], default="mixed",
                        help="Kịch bản tải: mixed (mặc định), read, write, auth")
    parser.add_argument("--burst", action="store_true", help="Chế độ tải đột biến (Burst load)")
    parser.add_argument("--spawn-device", action="store_true",
                        help="Tự động biên dịch và spawn thiết bị mô phỏng để test độc lập")
    parser.add_argument("--json-out", help="Đường dẫn file JSON để xuất kết quả đo đạc")

    args = parser.parse_args()

    proc = None
    if args.spawn_device:
        print("[*] Đang biên dịch và khởi chạy thiết bị mô phỏng tạm thời cho bài test chịu tải...")
        bin_path = os.path.join(".", "bin", "device_server")
        if not os.path.isfile(bin_path):
            os.makedirs("bin", exist_ok=True)
            res = subprocess.run(["gcc", "-Wall", "-Wextra", "-g", "-Icommon",
                                  "device_sim/device_server.c", "common/net_utils.c",
                                  "-o", bin_path])
            if res.returncode != 0:
                print(f"{Colors.RED}[ERROR] Biên dịch thất bại!{Colors.RESET}")
                sys.exit(1)

        test_port = 8877
        args.port = test_port
        proc = subprocess.Popen([bin_path, "BENCH01", "LIGHT", str(test_port), args.password, "Device_Benchmark"],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(0.5)

    try:
        report = run_load_test(
            host=args.host,
            port=args.port,
            password=args.password,
            concurrency=args.concurrency,
            total_requests=args.requests,
            scenario=args.scenario,
            burst_mode=args.burst
        )

        if args.json_out:
            with open(args.json_out, "w", encoding="utf-8") as f:
                json.dump(report, f, indent=2, ensure_ascii=False)
            print(f"[+] Đã lưu kết quả đo đạc vào {args.json_out}")

        if not report["passed"]:
            sys.exit(1)
    finally:
        if proc:
            proc.terminate()
            try:
                proc.wait(timeout=2.0)
            except subprocess.TimeoutExpired:
                proc.kill()

if __name__ == "__main__":
    main()
