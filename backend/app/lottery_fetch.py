"""
从福彩官方接口拉取 3D 开奖号, 写入 period_draw_results (按期号唯一)。

官方 API (免鉴权, 公开), 与 AA.exe 打印页使用同一地址:
  https://www.cwl.gov.cn/cwl_admin/front/cwlkj/search/kjxx/findDrawNotice
  ?name=3d&issueCount=...&issueStart=&issueEnd=&dayStart=&dayEnd=
  &pageNo=1&pageSize=30&week=&systemType=PC
"""
from __future__ import annotations

import logging
import re
from datetime import datetime

import httpx
from sqlalchemy import select
from sqlalchemy.orm import Session

from .database import SessionLocal
from .models import PeriodDrawResult, PeriodStats
from .routers.asa import _lookup_compensation

log = logging.getLogger("lottery_fetch")

_CWL_API = (
    "https://www.cwl.gov.cn/cwl_admin/front/cwlkj/search/kjxx/findDrawNotice"
    "?name=3d&issueCount=50&issueStart=&issueEnd=&dayStart=&dayEnd="
    "&pageNo=1&pageSize=30&week=&systemType=PC"
)
_HEADERS = {
    "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36",
    "Referer": "https://www.cwl.gov.cn/",
    "Accept": "application/json, text/plain, */*",
}


async def fetch_cwl_3d_results() -> list[dict]:
    """拉取最近 50 期 3D 开奖结果。返回 [{code, winning_number, date}, ...]。"""
    try:
        async with httpx.AsyncClient(
            timeout=15,
            verify=False,
            follow_redirects=True,
        ) as client:
            resp = await client.get(_CWL_API, headers=_HEADERS)
            resp.raise_for_status()
            data = resp.json()
    except Exception as exc:
        log.warning("cwl api fetch failed: %s", exc)
        return []

    state = data.get("state")
    if state not in (0, "0", None):
        log.warning(
            "cwl api bad state=%s message=%s",
            state,
            data.get("message"),
        )
        return []

    results = []
    for item in data.get("result", []):
        code = str(item.get("code", "")).strip()
        red = str(item.get("red", "")).strip()
        if not code or not red:
            continue
        digits = re.findall(r"\d", red)
        if len(digits) != 3:
            continue
        normalized = ",".join(digits)
        results.append({"code": code, "winning_number": normalized, "date": item.get("date", "")})
    return results


def save_draw_results(results: list[dict], db: Session) -> int:
    """写入 period_draw_results, 并同步已有 tongji 快照的赔付。返回新开/变更期数。"""
    if not results:
        return 0

    now = datetime.now()
    changed = 0
    code_map = {item["code"]: item for item in results}

    for code, item in code_map.items():
        normalized = item["winning_number"]
        draw_date = str(item.get("date") or "")
        existing = db.execute(
            select(PeriodDrawResult).where(PeriodDrawResult.code == code)
        ).scalar_one_or_none()
        if existing:
            if existing.winning_number == normalized and existing.draw_date == draw_date:
                continue
            existing.winning_number = normalized
            existing.draw_date = draw_date
            existing.fetched_at = now
            changed += 1
        else:
            db.add(PeriodDrawResult(
                code=code,
                winning_number=normalized,
                draw_date=draw_date,
                fetched_at=now,
            ))
            changed += 1

    _sync_period_stats_compensation(code_map, db, now)
    db.commit()
    return changed


def _sync_period_stats_compensation(
    code_map: dict[str, dict],
    db: Session,
    now: datetime,
) -> None:
    """若 period_stats 已有 tongji 快照, 按官方开奖号回填赔付。"""
    rows = db.execute(
        select(PeriodStats).where(PeriodStats.code.in_(code_map.keys()))
    ).scalars().all()
    for row in rows:
        item = code_map.get(row.code)
        if not item:
            continue
        normalized = item["winning_number"]
        compensation = _lookup_compensation(row.tongji_snapshot or [], normalized)
        if row.winning_number == normalized and row.total_compensation_fen == compensation:
            continue
        row.winning_number = normalized
        row.total_compensation_fen = compensation
        row.updated_at = now


async def daily_fetch_and_apply() -> dict:
    """每日定时任务: 拉取福彩官网开奖号并写入 period_draw_results。"""
    results = await fetch_cwl_3d_results()
    if not results:
        return {
            "updated_count": 0,
            "status": "api_failed",
            "message": "福彩官网开奖数据拉取失败",
        }

    db: Session = SessionLocal()
    try:
        changed = save_draw_results(results, db)
        latest = results[0]
        log.info(
            "daily lottery fetch: saved %d change(s), latest code=%s number=%s",
            changed,
            latest.get("code"),
            latest.get("winning_number"),
        )
        return {
            "updated_count": changed,
            "status": "ok" if changed else "already_up_to_date",
            "message": (
                f"已更新 {changed} 期开奖号，最新期 {latest.get('code')} → "
                f"{latest.get('winning_number', '').replace(',', '')}"
                if changed
                else f"开奖号已是最新，最新期 {latest.get('code')} → "
                f"{latest.get('winning_number', '').replace(',', '')}"
            ),
            "latest_code": latest.get("code"),
            "latest_winning_number": latest.get("winning_number"),
        }
    finally:
        db.close()
