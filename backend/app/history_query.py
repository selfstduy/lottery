"""打印历史查询条件，供 /ASA 与 /admin 共用。"""

from __future__ import annotations

from collections import defaultdict

from sqlalchemy import func, select
from sqlalchemy.orm import Session

from .models import PrintHistory

ZHU_PRICE_FEN = 200


def to_int(v) -> int:
    try:
        return int(v or 0)
    except (TypeError, ValueError):
        return 0


def build_history_filters(
    *,
    machine_code: str | None = None,
    code: str | None = None,
    code_start: str | None = None,
    code_end: str | None = None,
    zhanghao_id: str | None = None,
    combination_type: str | None = None,
    playing: str | None = None,
    include_deleted: bool = False,
) -> list:
    filters: list = []
    if not include_deleted:
        filters.append(PrintHistory.delete_type != "1")

    if machine_code:
        filters.append(PrintHistory.machine_code == machine_code)

    start = code_start or code or ""
    end = code_end or ""
    if start and end:
        filters.append(PrintHistory.code >= start)
        filters.append(PrintHistory.code <= end)
    elif start:
        filters.append(PrintHistory.code == start)

    if zhanghao_id and zhanghao_id != "0":
        filters.append(PrintHistory.zhanghao_id == zhanghao_id)

    if combination_type and combination_type != "2":
        filters.append(PrintHistory.combination_type == combination_type)

    if playing:
        filters.append(PrintHistory.playing.contains(playing))

    return filters


def history_filters_from_asa(fields: dict[str, str]) -> list:
    return build_history_filters(
        machine_code=fields.get("Machine_code", ""),
        code_start=fields.get("code_kaishi", "") or fields.get("code", ""),
        code_end=fields.get("code_jieshi", "") or fields.get("code_jieshu", ""),
        zhanghao_id=fields.get("zhanghao_id", ""),
        combination_type=fields.get("combination_type", ""),
    )


def is_hemai_row(row: PrintHistory) -> bool:
    return bool(row.combination_type and row.combination_type != "0")


def _hemai_group_key(row: PrintHistory) -> str:
    return f"{row.machine_code}:{row.combination_id}"


def history_row_sale_fen(row: PrintHistory) -> int:
    """散票=price(分); 合买=combination_price 已卖金额(分), 与客户端当期销量一致。"""
    if is_hemai_row(row):
        return to_int(row.combination_price)
    return to_int(row.price)


def sum_history_sale_fen(rows: list[PrintHistory]) -> int:
    total = 0
    seen_hemai: set[str] = set()
    for row in rows:
        if is_hemai_row(row):
            key = _hemai_group_key(row)
            if key in seen_hemai:
                continue
            seen_hemai.add(key)
            total += to_int(row.combination_price)
        else:
            total += to_int(row.price)
    return total


def count_history_units(rows: list[PrintHistory]) -> int:
    seen_hemai: set[str] = set()
    count = 0
    for row in rows:
        if is_hemai_row(row):
            key = _hemai_group_key(row)
            if key in seen_hemai:
                continue
            seen_hemai.add(key)
            count += 1
        else:
            count += 1
    return count


def sum_history_zhu(rows: list[PrintHistory]) -> int:
    hemai_zhu: dict[str, int] = {}
    total = 0
    for row in rows:
        if is_hemai_row(row):
            key = _hemai_group_key(row)
            hemai_zhu[key] = hemai_zhu.get(key, 0) + to_int(row.calculate)
        else:
            total += to_int(row.calculate)
    total += sum(hemai_zhu.values())
    return total


def _build_hemai_group_meta(rows: list[PrintHistory]) -> dict[str, dict]:
    groups: dict[str, list[PrintHistory]] = defaultdict(list)
    for row in rows:
        if is_hemai_row(row):
            groups[_hemai_group_key(row)].append(row)
    return {
        key: {
            "sale_fen": to_int(members[0].combination_price),
            "zhu": sum(to_int(m.calculate) for m in members),
        }
        for key, members in groups.items()
    }


def _iter_history_units(rows: list[PrintHistory]):
    hemai_meta = _build_hemai_group_meta(rows)
    seen_hemai: set[str] = set()
    for row in rows:
        if is_hemai_row(row):
            key = _hemai_group_key(row)
            if key in seen_hemai:
                continue
            seen_hemai.add(key)
            meta = hemai_meta[key]
            yield row.code, row.machine_code, meta["sale_fen"], 1, meta["zhu"]
        else:
            yield row.code, row.machine_code, to_int(row.price), 1, to_int(row.calculate)


def compute_stats(rows: list[PrintHistory]) -> dict:
    by_code: dict[str, dict] = defaultdict(lambda: {"count": 0, "price": 0, "zhu": 0})
    total_price = 0
    total_zhu = 0
    total_count = 0
    for code, _mc, sale, count, zhu in _iter_history_units(rows):
        total_price += sale
        total_zhu += zhu
        total_count += count
        bucket = by_code[code]
        bucket["count"] += count
        bucket["price"] += sale
        bucket["zhu"] += zhu

    by_code_list = [
        {
            "code": code,
            "count": stats["count"],
            "price": stats["price"],
            "zhu": stats["zhu"],
        }
        for code, stats in sorted(by_code.items(), reverse=True)
    ]

    return {
        "total_count": total_count,
        "total_price": total_price,
        "total_zhu": total_zhu,
        "by_code": by_code_list,
    }


def compute_stats_by_client(rows: list[PrintHistory]) -> dict:
    by_client: dict[str, dict] = defaultdict(lambda: {"count": 0, "price": 0, "zhu": 0})
    total_price = 0
    total_zhu = 0
    total_count = 0
    for _code, mc, sale, count, zhu in _iter_history_units(rows):
        total_price += sale
        total_zhu += zhu
        total_count += count
        bucket = by_client[mc]
        bucket["count"] += count
        bucket["price"] += sale
        bucket["zhu"] += zhu

    by_client_list = [
        {
            "machine_code": mc,
            "count": stats["count"],
            "price": stats["price"],
            "zhu": stats["zhu"],
        }
        for mc, stats in sorted(by_client.items(), key=lambda x: x[1]["price"], reverse=True)
    ]

    return {
        "total_count": total_count,
        "total_price": total_price,
        "total_zhu": total_zhu,
        "by_client": by_client_list,
    }


def aggregate_history_by_code(rows: list[PrintHistory]) -> dict[str, dict]:
    code_map: dict[str, dict] = defaultdict(lambda: {"count": 0, "sale_amount_fen": 0})
    for code, _mc, sale, count, _zhu in _iter_history_units(rows):
        bucket = code_map[code]
        bucket["count"] += count
        bucket["sale_amount_fen"] += sale
    return code_map


def query_overview_stats(db: Session, machine_code: str | None = None) -> dict:
    filters = build_history_filters(machine_code=machine_code)
    base = select(PrintHistory).where(*filters)

    total_records = db.scalar(
        select(func.count()).select_from(base.subquery())
    ) or 0

    rows = db.execute(base).scalars().all()
    total_price = sum_history_sale_fen(rows)
    total_codes = len({r.code for r in rows})

    today = datetime_today_start()
    today_new = sum(1 for r in rows if r.sale_time >= today)

    return {
        "totalRecords": total_records,
        "totalPrice": total_price,
        "todayNew": today_new,
        "totalCodes": total_codes,
    }


def datetime_today_start():
    from datetime import datetime

    now = datetime.now()
    return now.replace(hour=0, minute=0, second=0, microsecond=0)
