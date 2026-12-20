"""应用时区时间工具。远程服务器常为 UTC，统一按配置时区读写。"""

from __future__ import annotations

from datetime import datetime
from zoneinfo import ZoneInfo

from .config import get_settings


def app_timezone() -> ZoneInfo:
    return ZoneInfo(get_settings().lottery_fetch_timezone)


def app_now() -> datetime:
    """返回应用时区的 naive datetime，供 MySQL DateTime 字段写入。"""
    return datetime.now(app_timezone()).replace(tzinfo=None)


def serialize_datetime(value: datetime | None) -> str | None:
    """将 naive/aware datetime 序列化为带时区偏移的 ISO 字符串。"""
    if value is None:
        return None
    tz = app_timezone()
    if value.tzinfo is None:
        aware = value.replace(tzinfo=tz)
    else:
        aware = value.astimezone(tz)
    return aware.isoformat(timespec="seconds")
