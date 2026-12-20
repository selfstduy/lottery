"""
ASA 接口调试中间件: 把 /ASA/*.php 的请求体与响应体完整落盘, 方便排查
「统计3D」(tongji.php) / 「统计快乐8」(huoqulishiliebiao.php) 等接口实际收发了什么。

为什么需要它:
  客户端 (AA.exe) 的 net-*.log 网络 hook 只能稳定抓到 SEND(请求) 以及同步 socket
  的 RECV; ASA 的 HTTP 响应走的是 IOCP 异步收包路径, hook 抓不到, 所以日志里看不到
  接口返回内容。在服务端这一侧记录请求+响应是最可靠的查看方式。

输出:
  backend/logs/asa-debug.log  (UTF-8, 中文直接可读)
  每条记录包含: 时间 / 方法 / 路径 / 客户端IP / 请求体(原始UTF-8解码) / 响应状态 / 响应体(还原\\uXXXX后)
"""

from __future__ import annotations

import json
import logging
from datetime import datetime
from logging.handlers import RotatingFileHandler
from pathlib import Path

from starlette.middleware.base import BaseHTTPMiddleware
from starlette.requests import Request
from starlette.responses import Response

LOG_DIR = Path(__file__).resolve().parent.parent / "logs"
LOG_FILE = LOG_DIR / "asa-debug.log"

debug_log = logging.getLogger("asa.debug")


def setup_asa_debug_logger() -> None:
    LOG_DIR.mkdir(parents=True, exist_ok=True)
    if any(isinstance(h, RotatingFileHandler) for h in debug_log.handlers):
        return
    handler = RotatingFileHandler(
        LOG_FILE, maxBytes=5 * 1024 * 1024, backupCount=3, encoding="utf-8"
    )
    handler.setFormatter(logging.Formatter("%(message)s"))
    debug_log.addHandler(handler)
    debug_log.setLevel(logging.INFO)
    debug_log.propagate = False


def _decode_request_body(raw: bytes) -> str:
    if not raw:
        return ""
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("latin-1", errors="replace")


def _decode_response_body(raw: bytes) -> str:
    """响应是全 ASCII 的 JSON(中文为 \\uXXXX), 还原成可读中文方便阅读。"""
    if not raw:
        return ""
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("latin-1", errors="replace")
    try:
        return json.dumps(json.loads(text), ensure_ascii=False)
    except (json.JSONDecodeError, ValueError):
        return text


class ASADebugMiddleware(BaseHTTPMiddleware):
    """只记录 /ASA/ 前缀的接口, 其它路径原样放行不产生日志。"""

    async def dispatch(self, request: Request, call_next):
        if not request.url.path.startswith("/ASA/"):
            return await call_next(request)

        raw_body = await request.body()

        async def _receive():
            return {"type": "http.request", "body": raw_body, "more_body": False}

        request._receive = _receive  # 让下游路由还能重新读到 body

        response = await call_next(request)

        chunks = [chunk async for chunk in response.body_iterator]
        resp_body = b"".join(chunks)

        client_ip = request.client.host if request.client else "-"
        record = (
            f"\n===== [{datetime.now():%Y-%m-%d %H:%M:%S}] {request.method} "
            f"{request.url.path} from {client_ip} =====\n"
            f"--- REQUEST  body ---\n{_decode_request_body(raw_body)}\n"
            f"--- RESPONSE {response.status_code} ---\n{_decode_response_body(resp_body)}\n"
        )
        debug_log.info(record)

        return Response(
            content=resp_body,
            status_code=response.status_code,
            headers=dict(response.headers),
            media_type=response.media_type,
        )
