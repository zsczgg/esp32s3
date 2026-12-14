#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
============================================================
 云打印盒 · 云端接收服务器 + SQLite 数据库 + Web 管理后台
============================================================
 功能：
   1. 接收 ESP32-S3「云端入库」模式分段/整票推送的打印任务
   2. 自动识别 CPCL / ESC-POS / PDF / 文本，CPCL 自动转高清 PDF
   3. 任务元数据持久化存入 SQLite（data/printbox.db）
   4. 内置深色 Web 管理后台（浏览器打开 http://127.0.0.1:8766）
      支持实时查看、在线预览 PDF、下载原文件/PDF、删除任务

 启动：
   python cloud-server/server.py [--port 8766] [--token your_secret]
============================================================
"""
from __future__ import annotations

import argparse
import html
import json
import os
import sqlite3
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse

ROOT = Path(__file__).resolve().parent
DATA_DIR = ROOT / "data"
FILES_DIR = DATA_DIR / "files"
DB_PATH = DATA_DIR / "printbox.db"

sys.path.insert(0, str(ROOT.parent / "tools"))
try:
    from cpcl_to_pdf import cpcl_to_pdf
except Exception as _e:
    cpcl_to_pdf = None
    print(f"[warn] CPCL 转 PDF 模块不可用: {_e}")

AUTH_TOKEN = ""
PDF_DPI = 400
IDLE_FLUSH_SEC = 5.0

_db_lock = threading.Lock()
_buf_lock = threading.Lock()
_job_buf: dict[str, bytearray] = {}
_job_meta: dict[str, dict] = {}


def log(*args):
    print(f"[{time.strftime('%H:%M:%S')}]", *args, flush=True)


def init_db():
    DATA_DIR.mkdir(parents=True, exist_ok=True)
    FILES_DIR.mkdir(parents=True, exist_ok=True)
    with _db_lock:
        conn = sqlite3.connect(DB_PATH)
        conn.execute("""
            CREATE TABLE IF NOT EXISTS jobs (
                id          INTEGER PRIMARY KEY AUTOINCREMENT,
                ext_job_id  TEXT,
                device_name TEXT,
                client_ip   TEXT,
                kind        TEXT,
                byte_size   INTEGER,
                raw_file    TEXT,
                pdf_file    TEXT,
                status      TEXT,
                created_at  TEXT
            )
        """)
        conn.commit()
        conn.close()


def sniff_kind(data: bytes) -> str:
    if data[:4] == b"%PDF":
        return "pdf"
    if data[:8] == b"\x89PNG\r\n\x1a\n":
        return "png"
    head = data[:4096]
    if b"PAGE-WIDTH" in head or (b"SETMAG" in head and b"TEXT" in head):
        return "cpcl"
    if b"\x1b\x40" in head or b"\x1d\x56" in data or b"\x1d\x76\x30" in data:
        return "escpos"
    try:
        data.decode("utf-8")
        return "text"
    except Exception:
        return "binary"


def save_completed_job(key: str, data: bytes, meta: dict):
    if not data:
        return
    stamp = time.strftime("%Y%m%d-%H%M%S")
    ext_id = meta.get("job_id", "0")
    device = meta.get("device", "ESP32")
    cip = meta.get("client_ip", "")
    kind = sniff_kind(data)

    stem = f"{stamp}_{device}_{ext_id}_{int(time.time() * 1000) % 1000}"
    raw_name = f"{stem}.bin"
    raw_path = FILES_DIR / raw_name
    raw_path.write_bytes(data)

    pdf_name = ""
    status = "saved"
    if kind == "pdf":
        pdf_name = f"{stem}.pdf"
        (FILES_DIR / pdf_name).write_bytes(data)
        status = "pdf_ready"
    elif kind == "cpcl" and cpcl_to_pdf is not None:
        pdf_name = f"{stem}.pdf"
        try:
            cpcl_to_pdf(raw_path, FILES_DIR / pdf_name, dpi=PDF_DPI)
            status = "pdf_ready"
        except Exception as e:
            log(f"✗ CPCL 转 PDF 失败: {e}")
            pdf_name = ""
            status = "render_err"

    created = time.strftime("%Y-%m-%d %H:%M:%S")
    with _db_lock:
        conn = sqlite3.connect(DB_PATH)
        conn.execute(
            """INSERT INTO jobs
               (ext_job_id, device_name, client_ip, kind, byte_size, raw_file, pdf_file, status, created_at)
               VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)""",
            (ext_id, device, cip, kind, len(data), raw_name, pdf_name, status, created),
        )
        conn.commit()
        conn.close()
    log(f"✓ 入库成功: device={device} job={ext_id} kind={kind} {len(data)}B status={status}")


def flush_key(key: str, reason: str):
    with _buf_lock:
        buf = _job_buf.pop(key, None)
        meta = _job_meta.pop(key, {})
    if buf:
        log(f"[job {key}] 拼包完成 ({reason}), 共 {len(buf)}B")
        save_completed_job(key, bytes(buf), meta)


def idle_watcher():
    while True:
        time.sleep(1.0)
        now = time.time()
        with _buf_lock:
            expired = [k for k, m in _job_meta.items() if now - m.get("ts", 0) > IDLE_FLUSH_SEC]
        for k in expired:
            flush_key(k, "空闲超时")


def query_jobs(limit: int = 100) -> list[dict]:
    with _db_lock:
        conn = sqlite3.connect(DB_PATH)
        conn.row_factory = sqlite3.Row
        rows = conn.execute(
            "SELECT * FROM jobs ORDER BY id DESC LIMIT ?", (limit,)
        ).fetchall()
        conn.close()
    return [dict(r) for r in rows]


def get_job(row_id: int) -> dict | None:
    with _db_lock:
        conn = sqlite3.connect(DB_PATH)
        conn.row_factory = sqlite3.Row
        row = conn.execute("SELECT * FROM jobs WHERE id = ?", (row_id,)).fetchone()
        conn.close()
    return dict(row) if row else None


def delete_job(row_id: int) -> bool:
    row = get_job(row_id)
    if not row:
        return False
    for col in ("raw_file", "pdf_file"):
        fn = row.get(col)
        if fn:
            p = FILES_DIR / fn
            if p.is_file():
                try:
                    p.unlink()
                except Exception:
                    pass
    with _db_lock:
        conn = sqlite3.connect(DB_PATH)
        conn.execute("DELETE FROM jobs WHERE id = ?", (row_id,))
        conn.commit()
        conn.close()
    return True


WEB_HTML = """<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>云打印盒 · 云端面单库</title>
<style>
  :root{--bg:#0d1117;--card:#161b22;--bd:#2b3340;--fg:#f0f6fc;--dim:#8b949e;--blue:#58a6ff;--green:#3fb950;--red:#f85149;--purple:#bc8cff}
  *{box-sizing:border-box} body{margin:0;background:var(--bg);color:var(--fg);font:14px/1.5 -apple-system,BlinkMacSystemFont,"Segoe UI",sans-serif;padding:24px}
  .wrap{max-width:1040px;margin:0 auto}
  .hdr{display:flex;justify-content:space-between;align-items:center;margin-bottom:18px}
  h1{margin:0;font-size:20px;display:flex;align-items:center;gap:10px}
  .badge{font-size:12px;padding:2px 8px;border-radius:999px;background:#182b44;color:var(--blue);border:1px solid #388bfd}
  .stats{display:grid;grid-template-columns:repeat(3,1fr);gap:12px;margin-bottom:18px}
  .sc{background:var(--card);border:1px solid var(--bd);border-radius:10px;padding:14px 16px}
  .sc .k{color:var(--dim);font-size:12px} .sc .v{font-size:24px;font-weight:700;margin-top:4px}
  table{width:100%;border-collapse:collapse;background:var(--card);border:1px solid var(--bd);border-radius:10px;overflow:hidden}
  th,td{padding:11px 14px;text-align:left;border-bottom:1px solid var(--bd)}
  th{color:var(--dim);font-weight:600;font-size:12px;background:#131820}
  tr:last-child td{border-bottom:none}
  .tag{display:inline-block;padding:2px 8px;border-radius:6px;font-size:12px;background:#21262d;color:var(--purple)}
  .ok{color:var(--green)} .btn{display:inline-block;padding:4px 10px;border-radius:6px;border:1px solid var(--bd);color:var(--fg);text-decoration:none;font-size:12px;cursor:pointer;background:#21262d;margin-right:6px}
  .btn:hover{border-color:var(--blue);color:var(--blue)}
  .btn.del{color:var(--red);border-color:#6b3030} .btn.del:hover{background:#3a1818}
</style></head>
<body><div class="wrap">
  <div class="hdr">
    <h1>云打印盒 · 云端面单数据库 <span class="badge">SQLite</span></h1>
    <button class="btn" onclick="load()">刷新</button>
  </div>
  <div class="stats">
    <div class="sc"><div class="k">已入库任务</div><div class="v" id="st-cnt">0</div></div>
    <div class="sc"><div class="k">累计数据量</div><div class="v" id="st-sz">0 KB</div></div>
    <div class="sc"><div class="k">最新入库</div><div class="v" id="st-last" style="font-size:16px;padding-top:6px">--</div></div>
  </div>
  <table><thead><tr>
    <th>ID</th><th>时间</th><th>设备</th><th>类型</th><th>大小</th><th>操作</th>
  </tr></thead><tbody id="tb"></tbody></table>
</div>
<script>
async function load(){
  const r = await fetch('/api/jobs'); const list = await r.json();
  document.getElementById('st-cnt').textContent = list.length;
  const totalB = list.reduce((a,b)=>a+(b.byte_size||0),0);
  document.getElementById('st-sz').textContent = (totalB/1024).toFixed(1) + ' KB';
  document.getElementById('st-last').textContent = list[0] ? list[0].created_at : '--';
  const tb = document.getElementById('tb');
  if(!list.length){ tb.innerHTML='<tr><td colspan="6" style="text-align:center;color:#8b949e;padding:28px">暂无云端任务，请将 ESP32 输出模式切到「云端入库」后打印</td></tr>'; return; }
  tb.innerHTML = list.map(j => `<tr>
    <td>#${j.id}</td><td>${j.created_at}</td><td>${j.device_name}</td>
    <td><span class="tag">${j.kind}</span></td>
    <td>${(j.byte_size/1024).toFixed(1)} KB</td>
    <td>
      ${j.pdf_file ? `<a class="btn" target="_blank" href="/api/jobs/${j.id}/pdf">预览 PDF</a>` : ''}
      <a class="btn" href="/api/jobs/${j.id}/raw">下载原包</a>
      <button class="btn del" onclick="delJob(${j.id})">删除</button>
    </td></tr>`).join('');
}
async function delJob(id){ if(!confirm('删除 #' + id + '？')) return; await fetch('/api/jobs/' + id, {method:'DELETE'}); load(); }
load(); setInterval(load, 5000);
</script></body></html>"""


class CloudHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def _check_auth(self) -> bool:
        if not AUTH_TOKEN:
            return True
        auth = self.headers.get("Authorization", "")
        return auth == f"Bearer {AUTH_TOKEN}"

    def _send(self, code: int, body: bytes, ctype: str = "text/plain; charset=utf-8"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = urlparse(self.path).path
        if path == "/health":
            self._send(200, b"ok")
            return
        if path == "/" or path == "/index.html":
            self._send(200, WEB_HTML.encode("utf-8"), "text/html; charset=utf-8")
            return
        if path == "/api/jobs":
            data = json.dumps(query_jobs(100), ensure_ascii=False).encode("utf-8")
            self._send(200, data, "application/json; charset=utf-8")
            return
        if path.startswith("/api/jobs/"):
            parts = path.strip("/").split("/")
            if len(parts) == 4 and parts[2].isdigit():
                row = get_job(int(parts[2]))
                if not row:
                    self._send(404, b"not found")
                    return
                if parts[3] == "pdf" and row["pdf_file"]:
                    p = FILES_DIR / row["pdf_file"]
                    if p.is_file():
                        self._send(200, p.read_bytes(), "application/pdf")
                        return
                if parts[3] == "raw" and row["raw_file"]:
                    p = FILES_DIR / row["raw_file"]
                    if p.is_file():
                        self._send(200, p.read_bytes(), "application/octet-stream")
                        return
        self._send(404, b"not found")

    def do_DELETE(self):
        path = urlparse(self.path).path
        parts = path.strip("/").split("/")
        if len(parts) == 3 and parts[0] == "api" and parts[1] == "jobs" and parts[2].isdigit():
            ok = delete_job(int(parts[2]))
            self._send(200 if ok else 404, b"ok" if ok else b"not found")
            return
        self._send(404, b"not found")

    def do_POST(self):
        path = urlparse(self.path).path
        if path not in ("/api/print", "/print"):
            self._send(404, b"not found")
            return
        if not self._check_auth():
            self._send(401, b"unauthorized")
            return

        length = int(self.headers.get("Content-Length", "0") or 0)
        body = self.rfile.read(length) if length else b""

        job_id = self.headers.get("X-Job-Id", "0")
        seq = self.headers.get("X-Chunk-Seq", "0")
        final = self.headers.get("X-Final", "1") in ("1", "true", "True")
        device = self.headers.get("X-Device", "ESP32")
        key = f"{self.client_address[0]}:{job_id}"

        log(f"<- {device} job={job_id} seq={seq} final={final} {len(body)}B")
        with _buf_lock:
            _job_buf.setdefault(key, bytearray()).extend(body)
            _job_meta[key] = {
                "job_id": job_id,
                "device": device,
                "client_ip": self.client_address[0],
                "ts": time.time(),
            }

        if final:
            threading.Thread(
                target=flush_key, args=(key, f"final seq={seq}"), daemon=True
            ).start()

        self._send(200, b"ok")

    def log_message(self, fmt, *args):
        pass


def main():
    global AUTH_TOKEN
    ap = argparse.ArgumentParser(description="云打印盒 · 云端数据库服务与 Web 后台")
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=8766)
    ap.add_argument("--token", default=os.environ.get("PRINTBOX_CLOUD_TOKEN", ""))
    a = ap.parse_args()
    AUTH_TOKEN = a.token

    init_db()
    threading.Thread(target=idle_watcher, daemon=True).start()

    log("=" * 52)
    log(" 云打印盒 · 云端数据库服务 + Web 后台")
    log(f" Web 后台 : http://127.0.0.1:{a.port}")
    log(f" API 入口 : POST http://<本机IP>:{a.port}/api/print")
    log(f" SQLite   : {DB_PATH}")
    log(f" Token    : {'已启用' if AUTH_TOKEN else '未启用'}")
    log("=" * 52)

    srv = ThreadingHTTPServer((a.host, a.port), CloudHandler)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        srv.shutdown()


if __name__ == "__main__":
    main()
