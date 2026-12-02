#!/usr/bin/env python3
"""v2.11 mock QWeather server for test_weather.c (host test only).

Plain-HTTP stand-in for the dedicated host: three endpoints, canned
JSON shaped exactly like the real responses verified live 2026-12-02
(Fuzhou 101230101: now.temp 28, 多云; hourly 24 entries; daily 7).
Different data per location id, so the test can prove a city switch
actually re-queried: 广州 101280101 -> 31°C 晴, 深圳 101280601 -> 30°C 阴.

Every request is appended (flushed) to the log file given by env
WX_MOCK_LOG (or argv[2]), one line: "GET <path>?<query>". The test
counts lines per location id to prove "one refresh = 3 GETs" and
"switching city queries immediately". The key query param is the
test dummy "testkey" only -- never the real key. Responses are
encoded with ensure_ascii=False (raw UTF-8, like the real API):
the app's jsmn parser copies string bytes verbatim and does NOT
decode backslash-u escapes, so an escaped mock would show literal
escape text in the labels instead of the real characters.

Usage: python3 test/mock_qweather.py 18766
  (started by test/run_asan.sh with cwd = the v2_11 scratch dir)

Env:
  WX_MOCK_GZIP=1    -- gzip-compress every JSON body (Content-Encoding:
                       gzip), like the real QWeather edge, which gzips
                       unconditionally (v2.11.1: the app must gunzip).
  WX_MOCK_CORRUPT=1 -- the /v7/weather/now body is gzip magic + garbage,
                       so the app must fail cleanly with 天气数据解压失败.
"""
import gzip
import json
import os
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

LOG = os.environ.get("WX_MOCK_LOG", "mock_qweather_requests.log")
GZIP = os.environ.get("WX_MOCK_GZIP") == "1"
CORRUPT = os.environ.get("WX_MOCK_CORRUPT") == "1"


def hourly(temps, precips, start_hour=16):
    out = []
    for i, (t, p) in enumerate(zip(temps, precips)):
        h = (start_hour + i) % 24
        day = 2 + (start_hour + i) // 24
        out.append({
            "fxTime": f"2026-12-{day:02d}T{h:02d}:00+08:00",
            "temp": str(t), "text": "多云", "windDir": "南风",
            "windScale": "2", "windSpeed": "9", "humidity": "52",
            "precip": f"{p:.1f}",
        })
    return out


def daily(maxs, mins, precips):
    out = []
    for i, (mx, mn, p) in enumerate(zip(maxs, mins, precips)):
        out.append({
            "fxDate": f"2026-12-{2 + i:02d}",
            "tempMax": str(mx), "tempMin": str(mn), "precip": f"{p:.1f}",
            "textDay": "多云", "textNight": "晴",
        })
    return out


CITIES = {
    "101230101": {  # 福州
        "now": {"temp": "28", "text": "多云", "feelsLike": "29",
                "humidity": "52", "windDir": "南风", "windScale": "2",
                "windSpeed": "9", "precip": "0.0",
                "obsTime": "2026-12-02T14:48+08:00"},
        "hourly_temp": [26, 25, 24, 23, 22, 22, 23, 25, 27, 28, 29, 29,
                        28, 28, 27, 26, 25, 24, 23, 22, 21, 21, 22, 24],
        "hourly_precip": [0.0] * 5 + [0.5] + [0.0] * 7 + [1.2] + [0.0] * 10,
        "daily_max": [28, 29, 30, 27, 26, 28, 29],
        "daily_min": [18, 19, 20, 18, 17, 19, 20],
        "daily_precip": [0.0, 0.0, 0.5, 1.0, 0.0, 0.0, 0.2],
    },
    "101280101": {  # 广州
        "now": {"temp": "31", "text": "晴", "feelsLike": "33",
                "humidity": "48", "windDir": "东南风", "windScale": "3",
                "windSpeed": "12", "precip": "0.0",
                "obsTime": "2026-12-02T14:48+08:00"},
        "hourly_temp": [29, 28, 27, 27, 26, 26, 27, 29, 30, 31, 32, 32,
                        31, 31, 30, 29, 28, 28, 27, 27, 26, 26, 27, 28],
        "hourly_precip": [0.0] * 24,
        "daily_max": [31, 32, 31, 30, 29, 31, 32],
        "daily_min": [22, 23, 22, 21, 21, 22, 23],
        "daily_precip": [0.0] * 7,
    },
    "101280601": {  # 深圳
        "now": {"temp": "30", "text": "阴", "feelsLike": "31",
                "humidity": "55", "windDir": "东风", "windScale": "2",
                "windSpeed": "8", "precip": "0.0",
                "obsTime": "2026-12-02T14:48+08:00"},
        "hourly_temp": [28, 27, 26, 26, 25, 25, 26, 28, 29, 30, 30, 30,
                        29, 29, 28, 28, 27, 27, 26, 26, 25, 25, 26, 27],
        "hourly_precip": [0.0] * 24,
        "daily_max": [30, 31, 30, 29, 28, 30, 31],
        "daily_min": [21, 22, 21, 20, 20, 21, 22],
        "daily_precip": [0.0] * 7,
    },
}


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        u = urlparse(self.path)
        qs = parse_qs(u.query)
        loc = qs.get("location", [""])[0]
        with open(LOG, "a", encoding="utf-8") as f:
            f.write(f"GET {self.path}\n")
        city = CITIES.get(loc)
        if city is None:
            body = {"code": "404", "error": "unknown location"}
            data = json.dumps(body).encode()
            self.send_response(200)
        elif u.path == "/v7/weather/now":
            data = json.dumps({"code": "200",
                               "updateTime": "2026-12-02T15:04+08:00",
                               "now": city["now"]},
                              ensure_ascii=False).encode("utf-8")
            self.send_response(200)
        elif u.path == "/v7/weather/24h":
            data = json.dumps({"code": "200",
                               "updateTime": "2026-12-02T15:04+08:00",
                               "hourly": hourly(city["hourly_temp"],
                                                city["hourly_precip"])},
                              ensure_ascii=False).encode("utf-8")
            self.send_response(200)
        elif u.path == "/v7/weather/7d":
            data = json.dumps({"code": "200",
                               "updateTime": "2026-12-02T15:04+08:00",
                               "daily": daily(city["daily_max"],
                                              city["daily_min"],
                                              city["daily_precip"])},
                              ensure_ascii=False).encode("utf-8")
            self.send_response(200)
        else:
            data = json.dumps({"code": "404"}).encode()
            self.send_response(404)
        # v2.11.1: corrupt mode poisons only the now body (gzip magic +
        # garbage); the worker fails at the first fetch, so 24h/7d are
        # never reached. Gzip mode compresses every body, like the real
        # edge (which gzips even when the client does not ask).
        if CORRUPT and u.path == "/v7/weather/now":
            data = b"\x1f\x8b" + b"garbagegarbagegarbage"
            self.send_header("Content-Encoding", "gzip")
        elif GZIP:
            data = gzip.compress(data)
            self.send_header("Content-Encoding", "gzip")
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 18766
    if len(sys.argv) > 2:
        LOG = sys.argv[2]
    open(LOG, "w", encoding="utf-8").close()  # fresh log per run
    ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()
