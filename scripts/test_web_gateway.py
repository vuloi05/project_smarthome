#!/usr/bin/env python3
"""
Kiểm thử tích hợp End-to-End cho Smart Home Web Gateway (web_dashboard + device_server)
Chạy trong thư mục tạm để không ảnh hưởng client_data.db hoặc file log của workspace.
"""

import sys
import os
import time
import json
import shutil
import tempfile
import subprocess
import urllib.request
import urllib.error


class Colors:
    GREEN = "\033[92m"
    RED = "\033[91m"
    BLUE = "\033[94m"
    BOLD = "\033[1m"
    RESET = "\033[0m"


def http_get(url, timeout=3.0):
    req = urllib.request.Request(url, method="GET")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.status, resp.read().decode("utf-8", errors="ignore")


def main():
    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    device_bin = os.path.join(repo_root, "bin", "device_server")
    web_bin = os.path.join(repo_root, "bin", "web_dashboard")

    if not os.path.isfile(device_bin) or not os.path.isfile(web_bin):
        print(f"{Colors.RED}[ERROR] Chưa biên dịch bin/device_server hoặc bin/web_dashboard. Hãy chạy 'make all' trước.{Colors.RESET}")
        sys.exit(1)

    device_port = 8898
    web_port = 18080
    base_url = f"http://127.0.0.1:{web_port}"

    passed = 0
    failed = 0

    def check(name, fn):
        nonlocal passed, failed
        t0 = time.perf_counter()
        try:
            detail = fn()
            lat = (time.perf_counter() - t0) * 1000
            suffix = f" [{detail}]" if detail else ""
            print(f"  {Colors.GREEN}✓ PASS{Colors.RESET} - {name}{suffix} ({lat:.2f} ms)")
            passed += 1
        except Exception as e:
            print(f"  {Colors.RED}✗ FAIL{Colors.RESET} - {name}: {e}")
            failed += 1

    tmpdir = tempfile.mkdtemp(prefix="smarthome_webtest_")
    dev_proc = None
    web_proc = None

    try:
        print(f"\n{Colors.BOLD}=== KIỂM THỬ END-TO-END WEB GATEWAY DASHBOARD ==={Colors.RESET}")
        dev_proc = subprocess.Popen(
            [device_bin, "WEBTEST01", "LIGHT", str(device_port), "123456", "Den_Web_Test"],
            cwd=tmpdir,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        web_proc = subprocess.Popen(
            [web_bin, str(web_port)],
            cwd=tmpdir,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        time.sleep(0.5)

        def test_index_html():
            status, body = http_get(f"{base_url}/")
            assert status == 200, f"Status {status}"
            assert "Smart Home" in body or "SMART HOME" in body.upper(), "Thiếu tiêu đề Smart Home"
            return f"{len(body)} bytes"

        def test_health_api():
            status, body = http_get(f"{base_url}/api/health")
            assert status == 200
            data = json.loads(body)
            assert data.get("ok") is True and data.get("status") == "UP", f"Body: {data}"
            assert data.get("total_http_requests", 0) >= 2
            return f"uptime={data['uptime_sec']}s, reqs={data['total_http_requests']}"

        def test_crud_house_room():
            _, b1 = http_get(f"{base_url}/api/house/add?name=Nha_WebTest")
            assert json.loads(b1).get("ok") is True
            _, b2 = http_get(f"{base_url}/api/room/add?house_id=1&name=Phong_Khach")
            assert json.loads(b2).get("ok") is True
            _, b3 = http_get(f"{base_url}/api/state")
            state = json.loads(b3)
            house_names = [h.get("name") for h in state.get("houses", [])]
            room_names = [r.get("name") for r in state.get("rooms", [])]
            assert "Nha_WebTest" in house_names, f"Houses: {house_names}"
            assert "Phong_Khach" in room_names, f"Rooms: {room_names}"
            return f"{len(house_names)} houses, {len(room_names)} rooms"

        def test_device_add_and_auth():
            _, b1 = http_get(
                f"{base_url}/api/device/add?dev_id=WEBTEST01&type=LIGHT&name=Den_Web&room_id=1&ip=127.0.0.1&port={device_port}"
            )
            assert json.loads(b1).get("ok") is True
            _, b2 = http_get(f"{base_url}/api/device/auth?dev_id=WEBTEST01&pass=123456")
            res = json.loads(b2)
            assert res.get("ok") is True, f"Auth failed: {res}"
            return "AUTH_OK"

        def test_device_cmd():
            _, body = http_get(f"{base_url}/api/device/cmd?dev_id=WEBTEST01&cmd=SET_POWER%7CON")
            res = json.loads(body)
            assert res.get("ok") is True and "POWER_OK|ON" in res.get("msg", ""), f"Cmd failed: {res}"
            return "SET_POWER ON ok"

        def test_device_metrics():
            _, body = http_get(f"{base_url}/api/device/metrics?dev_id=WEBTEST01")
            res = json.loads(body)
            assert res.get("ok") is True and res.get("dev_id") == "WEBTEST01", f"Metrics failed: {res}"
            assert res.get("total_requests", 0) >= 2
            return f"total_req={res['total_requests']}, peak_conn={res['peak_connections']}"

        def test_404():
            status, body = http_get(f"{base_url}/not-exist-endpoint")
            assert status == 200 and "404 Not Found" in body
            return "404 Not Found"

        check("GET / (HTML Dashboard)", test_index_html)
        check("GET /api/health (Gateway Healthcheck)", test_health_api)
        check("GET /api/house/add + /api/room/add + /api/state", test_crud_house_room)
        check("GET /api/device/add + /api/device/auth (TCP Auth)", test_device_add_and_auth)
        check("GET /api/device/cmd (SET_POWER ON)", test_device_cmd)
        check("GET /api/device/metrics (Device Metrics JSON)", test_device_metrics)
        check("GET /not-exist-endpoint (404 fallback)", test_404)

        print(f"\n{Colors.BOLD}=== KẾT QUẢ WEB GATEWAY TEST ==={Colors.RESET}")
        print(f"Tổng số test: {passed + failed} | Passed: {Colors.GREEN}{passed}{Colors.RESET} | Failed: {Colors.RED if failed else Colors.GREEN}{failed}{Colors.RESET}\n")

        if failed > 0:
            sys.exit(1)
    finally:
        for p in (web_proc, dev_proc):
            if p is not None:
                p.terminate()
                try:
                    p.wait(timeout=2.0)
                except subprocess.TimeoutExpired:
                    p.kill()
        shutil.rmtree(tmpdir, ignore_errors=True)


if __name__ == "__main__":
    main()
