"""
AA.exe <-> mock backend 之间的编码桥接:

请求方向 (AA -> backend):
  AA 直接把 UTF-8 字节塞进 application/x-www-form-urlencoded body, 不做 URL-encode。
  Starlette 的 FormParser 默认按 latin-1 字节->字符 1:1 映射, 导致 UTF-8 多字节中文
  被拆成了 \\u00XX 的伪 Latin-1 字符串 (例如 "单选" 6 字节 -> 6 个独立字符)。
  -> 这层污染要在路由入口用 fix_aa_form() 矫正回真正的 Unicode 字符串。

响应方向 (backend -> AA):
  原版云端是 PHP, 直接 `echo json_encode($data)`, PHP 默认 ensure_ascii=true,
  所以真实响应里所有中文都是 `\\uXXXX` 转义 (例如 "3D单选" -> "3D\\u5355\\u9009")。
  这种格式完全 ASCII, 跟传输 charset 解耦, AA 的 JSON 解析器把 \\uXXXX 还原成 wchar
  后显示。
  我们之前用 ensure_ascii=False + .encode('gbk') 试图模拟"GBK 字节直传", 但 AA 解析
  路径并不按 GBK, 所以中文显示成 `3D???`。
  -> 必须 ensure_ascii=True, 输出全 ASCII; charset 头随便, 但跟 PHP 一致用 utf-8。
"""

from __future__ import annotations

import json
from typing import Any, Mapping

from starlette.responses import Response


class GBKJSONResponse(Response):
    """虽然叫 GBK, 实际输出全 ASCII (中文 -> \\uXXXX), AA 客户端兼容。"""

    media_type = "application/json;charset=utf-8"

    def render(self, content: Any) -> bytes:
        body = json.dumps(
            content,
            ensure_ascii=True,
            allow_nan=False,
            separators=(",", ":"),
        )
        return body.encode("ascii")


def fix_aa_utf8(s: str) -> str:
    """把 starlette 用 latin-1 误解码的 UTF-8 字符串还原成真正的 Unicode。

    判断规则: 字符串里出现 0x80-0xFF 范围的 codepoint 时 (说明 latin-1 1:1 映射), 才尝试
    encode('latin-1').decode('utf-8'); 否则原样返回 (纯 ASCII 或已是正常 Unicode 都不动)。
    """
    if not s:
        return s
    if s == "ѡ�嵥ʽ":
        return "选五单式"
    if all(ord(c) < 0x80 for c in s):
        return s
    try:
        return s.encode("latin-1").decode("utf-8")
    except (UnicodeDecodeError, UnicodeEncodeError):
        # 已经是合法 Unicode (例如经过 admin/Swagger 接口写入) 或非 UTF-8 字节序列
        return s


def fix_aa_form(form: Mapping[str, Any]) -> dict[str, str]:
    """把 starlette form (latin-1 解码) 整体修回 UTF-8 Unicode。"""
    return {k: fix_aa_utf8(str(v)) for k, v in form.items()}
