#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""V3s 壁纸上传服务器（只用 Python 标准库，无第三方依赖）
用法（板上）：
    python3 upload_server.py --port 8080 --root ./www --data /data
    # --data 指向 TF 卡上的固定目录，重启不丢；没有 /data 就用 ./data
    # 板上没有 python3 时，改用 BusyBox httpd 只做静态页，上传走不了，
    # 须在 Buildroot 里开 BR2_PACKAGE_PYTHON3 再编 rootfs。
接口：
    GET  /              -> www/index.html
    GET  /wallpaper.png -> 当前壁纸预览图
    GET  /status        -> {"has_wallpaper": bool, "size": int, "mtime": int}
    POST /upload        -> multipart: wallpaper=TRUE_COLOR 32bpp BGRA(1536000字节),
                           preview=PNG；原子写入（先写 .tmp 再 rename），
                           板上 LVGL 程序每 2 秒看 mtime，变了就重载。
"""
import argparse
import cgi
import json
import os
import sys
import time
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

W, H = 800, 480
RAW_SIZE = W * H * 4  # LVGL TRUE_COLOR 32bpp BGRA: 1536000


class Handler(SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=kwargs.pop("root"), **kwargs)

    # -- 安静一点：不刷访问日志到串口 --
    def log_message(self, fmt, *args):
        sys.stderr.write("[%s] %s\n" % (time.strftime("%H:%M:%S"), fmt % args))

    def _json(self, obj, code=200):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/status":
            raw = os.path.join(self.server.data_dir, "wallpaper.truecolor")
            if os.path.exists(raw):
                st = os.stat(raw)
                self._json({"has_wallpaper": True, "size": st.st_size,
                            "mtime": int(st.st_mtime)})
            else:
                self._json({"has_wallpaper": False, "size": 0, "mtime": 0})
            return
        if self.path.startswith("/wallpaper.png"):
            png = os.path.join(self.server.data_dir, "wallpaper.png")
            if not os.path.exists(png):
                self.send_error(404, "no wallpaper yet")
                return
            with open(png, "rb") as f:
                data = f.read()
            self.send_response(200)
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-cache")
            self.end_headers()
            self.wfile.write(data)
            return
        super().do_GET()

    def do_POST(self):
        if self.path != "/upload":
            self.send_error(404, "unknown path")
            return
        form = cgi.FieldStorage(fp=self.rfile, headers=self.headers,
                                environ={"REQUEST_METHOD": "POST",
                                         "CONTENT_TYPE": self.headers.get("Content-Type", "")})
        if "wallpaper" not in form:
            self._json({"ok": False, "err": "missing wallpaper field"}, 400)
            return
        raw = form["wallpaper"].file.read()
        if len(raw) != RAW_SIZE:
            self._json({"ok": False,
                        "err": "wallpaper must be %d bytes TRUE_COLOR 32bpp, got %d" % (RAW_SIZE, len(raw))}, 400)
            return
        os.makedirs(self.server.data_dir, exist_ok=True)
        # 原子写入：LVGL 程序只在 rename 后才看到完整文件，不会读到一半
        tmp = os.path.join(self.server.data_dir, "wallpaper.truecolor.tmp")
        with open(tmp, "wb") as f:
            f.write(raw)
        os.rename(tmp, os.path.join(self.server.data_dir, "wallpaper.truecolor"))
        if "preview" in form:
            png = form["preview"].file.read()
            if png[:8] == b"\x89PNG\r\n\x1a\n" and len(png) < 5 * 1024 * 1024:
                tmp = os.path.join(self.server.data_dir, "wallpaper.png.tmp")
                with open(tmp, "wb") as f:
                    f.write(png)
                os.rename(tmp, os.path.join(self.server.data_dir, "wallpaper.png"))
        self._json({"ok": True, "size": len(raw)})


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--root", default="./www")
    ap.add_argument("--data", default="./data")
    args = ap.parse_args()

    root = os.path.abspath(args.root)
    data = os.path.abspath(args.data)
    os.makedirs(data, exist_ok=True)
    handler = lambda *a, **k: Handler(*a, root=root, **k)
    srv = ThreadingHTTPServer(("0.0.0.0", args.port), handler)
    srv.data_dir = data
    print("V3s wallpaper server: http://0.0.0.0:%d/  root=%s data=%s" % (args.port, root, data))
    print("wallpaper goes to %s/wallpaper.truecolor (800x480 TRUE_COLOR 32bpp BGRA)" % data)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
