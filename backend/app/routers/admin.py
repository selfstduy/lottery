"""
管理后台 REST API。AA.exe 不调用。
"""

from collections import defaultdict

from fastapi import APIRouter, Depends
from sqlalchemy import func, select
from sqlalchemy.orm import Session

from ..admin_auth import create_token, get_current_admin
from ..admin_common import fail, ok
from ..config import get_settings
from ..database import get_db
from ..history_query import (
    aggregate_history_by_code,
    build_history_filters,
    compute_stats_by_client,
    query_overview_stats,
    to_int,
)
from ..models import ClientMachine, PeriodDrawResult, PeriodStats, PrintHistory
from ..schemas import ClientMachineNoteIn, LoginIn, PrintHistoryIn, PrintHistoryOut, SystemLoginAddressIn
from ..datetime_utils import app_now, serialize_datetime
from ..security import default_machine_note
from ..system_settings import get_login_address, set_login_address

router = APIRouter(prefix="/admin", tags=["admin"])


def _machine_out(row: ClientMachine) -> dict:
    return {
        "id": row.id,
        "machine_code": row.machine_code,
        "status": row.status,
        "first_seen_at": serialize_datetime(row.first_seen_at),
        "last_seen_at": serialize_datetime(row.last_seen_at),
        "approved_at": serialize_datetime(row.approved_at),
        "last_endpoint": row.last_endpoint,
        "last_reason": row.last_reason,
        "note": row.note or default_machine_note(row.machine_code),
    }


def _history_out(row: PrintHistory, machine_notes: dict[str, str] | None = None) -> dict:
    data = PrintHistoryOut.model_validate(row).model_dump(mode="json")
    machine_notes = machine_notes or {}
    data["client_note"] = machine_notes.get(row.machine_code) or default_machine_note(row.machine_code)
    return data


@router.post("/auth/login")
def admin_login(payload: LoginIn):
    settings = get_settings()
    if payload.password != settings.admin_password:
        return fail(401, "密码错误")
    token = create_token()
    return ok(
        {
            "token": token,
            "userInfo": {"nickname": settings.account_notes},
        },
        message="登录成功",
    )


@router.get("/stats")
def stats_overview(
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    data = query_overview_stats(db)
    return ok(data)


@router.get("/stats/report")
def stats_report(
    code_start: str = "",
    code_end: str = "",
    zhanghao_id: str | None = None,
    combination_type: str | None = None,
    machine_code: str | None = None,
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    mc_filter = machine_code or None
    filters = build_history_filters(
        machine_code=mc_filter,
        code_start=code_start or None,
        code_end=code_end or None,
        zhanghao_id=zhanghao_id,
        combination_type=combination_type,
    )
    rows = db.execute(
        select(PrintHistory).where(*filters).order_by(PrintHistory.sale_time.desc())
    ).scalars().all()
    stats = compute_stats_by_client(rows)

    all_mcs = {item["machine_code"] for item in stats["by_client"]}
    codes_in_result = {row.code for row in rows}

    note_rows = db.execute(
        select(ClientMachine).where(ClientMachine.machine_code.in_(all_mcs))
    ).scalars().all() if all_mcs else []
    note_map = {
        r.machine_code: r.note or default_machine_note(r.machine_code)
        for r in note_rows
    }

    period_rows = db.execute(
        select(PeriodStats).where(
            PeriodStats.machine_code.in_(all_mcs),
            PeriodStats.code.in_(codes_in_result),
        )
    ).scalars().all() if all_mcs and codes_in_result else []

    compensation_map: dict[str, int] = defaultdict(int)
    for pr in period_rows:
        compensation_map[pr.machine_code] += pr.total_compensation_fen

    for item in stats["by_client"]:
        mc = item["machine_code"]
        item["client_note"] = note_map.get(mc) or default_machine_note(mc)
        item["total_compensation_fen"] = compensation_map.get(mc, 0)

    return ok(stats)


@router.post("/stats/fetch-winning")
async def fetch_winning_numbers(
    _: dict = Depends(get_current_admin),
):
    """手动从福彩官网拉取开奖号, 写入 period_draw_results, 报表按期号匹配展示。"""
    from ..lottery_fetch import daily_fetch_and_apply
    try:
        result = await daily_fetch_and_apply()
        return ok(result)
    except Exception as exc:
        return fail(500, f"拉取失败: {exc}")


@router.get("/stats/detail")
def stats_detail(
    machine_code: str,
    code_start: str = "",
    code_end: str = "",
    zhanghao_id: str | None = None,
    combination_type: str | None = None,
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    """返回某客户端在筛选范围内的按期号拆分明细。"""
    if not machine_code:
        return fail(400, "缺少 machine_code 参数")

    filters = build_history_filters(
        machine_code=machine_code,
        code_start=code_start or None,
        code_end=code_end or None,
        zhanghao_id=zhanghao_id,
        combination_type=combination_type,
    )
    rows = db.execute(select(PrintHistory).where(*filters)).scalars().all()

    code_map = aggregate_history_by_code(rows)
    codes = list(code_map.keys())
    period_rows = db.execute(
        select(PeriodStats).where(
            PeriodStats.machine_code == machine_code,
            PeriodStats.code.in_(codes),
        )
    ).scalars().all() if codes else []
    period_map = {pr.code: pr for pr in period_rows}

    draw_rows = db.execute(
        select(PeriodDrawResult).where(PeriodDrawResult.code.in_(codes))
    ).scalars().all() if codes else []
    draw_map = {row.code: row.winning_number for row in draw_rows}

    note_row = db.execute(
        select(ClientMachine).where(ClientMachine.machine_code == machine_code)
    ).scalar_one_or_none()
    if note_row:
        client_note = note_row.note or default_machine_note(machine_code)
    else:
        client_note = default_machine_note(machine_code)

    periods = [
        {
            "code": code,
            "count": stats["count"],
            "sale_amount_fen": stats["sale_amount_fen"],
            "winning_number": draw_map.get(code, ""),
            "total_compensation_fen": period_map.get(code).total_compensation_fen if code in period_map else 0,
        }
        for code, stats in sorted(code_map.items(), reverse=True)
    ]
    return ok({
        "machine_code": machine_code,
        "client_note": client_note,
        "periods": periods,
    })


@router.get("/history")
def list_history(
    pageNum: int = 1,
    pageSize: int = 10,
    machine_code: str | None = None,
    code: str | None = None,
    zhanghao_id: str | None = None,
    playing: str | None = None,
    combination_type: str | None = None,
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    filters = build_history_filters(
        machine_code=machine_code or None,
        code=code,
        zhanghao_id=zhanghao_id,
        playing=playing,
        combination_type=combination_type,
    )
    base = select(PrintHistory).where(*filters)
    total = db.scalar(select(func.count()).select_from(base.subquery())) or 0
    offset = max(pageNum - 1, 0) * pageSize
    rows = db.execute(
        base.order_by(PrintHistory.sale_time.desc()).offset(offset).limit(pageSize)
    ).scalars().all()
    machine_codes = {r.machine_code for r in rows if r.machine_code}
    note_rows = db.execute(
        select(ClientMachine).where(ClientMachine.machine_code.in_(machine_codes))
    ).scalars().all() if machine_codes else []
    machine_notes = {
        r.machine_code: r.note or default_machine_note(r.machine_code)
        for r in note_rows
    }
    records = [_history_out(r, machine_notes) for r in rows]
    return ok({"records": records, "total": total})


@router.get("/history/{row_id}")
def get_history(
    row_id: int,
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    row = db.get(PrintHistory, row_id)
    if not row:
        return fail(404, "记录不存在")
    note_row = db.execute(
        select(ClientMachine).where(ClientMachine.machine_code == row.machine_code)
    ).scalar_one_or_none()
    machine_notes = {}
    if note_row:
        machine_notes[note_row.machine_code] = note_row.note or default_machine_note(note_row.machine_code)
    return ok(_history_out(row, machine_notes))


@router.post("/history", status_code=201)
def create_history(
    payload: PrintHistoryIn,
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    row = PrintHistory(**payload.model_dump())
    db.add(row)
    db.commit()
    db.refresh(row)
    return ok(PrintHistoryOut.model_validate(row).model_dump(mode="json"), message="创建成功")


@router.delete("/history/{row_id}")
def delete_history(
    row_id: int,
    hard: bool = False,
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    row = db.get(PrintHistory, row_id)
    if not row:
        return fail(404, "记录不存在")
    if hard:
        db.delete(row)
    else:
        row.delete_type = "1"
    db.commit()
    return ok(message="删除成功")


@router.get("/client-machines")
def list_client_machines(
    status: str | None = None,
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    stmt = select(ClientMachine)
    if status:
        stmt = stmt.where(ClientMachine.status == status)
    rows = db.execute(
        stmt.order_by(ClientMachine.status.desc(), ClientMachine.last_seen_at.desc())
    ).scalars().all()
    return ok([_machine_out(row) for row in rows])


@router.post("/client-machines/{machine_code}/approve")
def approve_client_machine(
    machine_code: str,
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    row = db.execute(
        select(ClientMachine).where(ClientMachine.machine_code == machine_code)
    ).scalar_one_or_none()
    now = app_now()
    if not row:
        row = ClientMachine(
            machine_code=machine_code,
            status="approved",
            first_seen_at=now,
            last_seen_at=now,
            approved_at=now,
            note=default_machine_note(machine_code),
        )
        db.add(row)
    else:
        row.status = "approved"
        row.approved_at = now
    db.commit()
    db.refresh(row)
    return ok(_machine_out(row), message="授权成功")


@router.post("/client-machines/{machine_code}/note")
def update_client_machine_note(
    machine_code: str,
    payload: ClientMachineNoteIn,
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    row = db.execute(
        select(ClientMachine).where(ClientMachine.machine_code == machine_code)
    ).scalar_one_or_none()
    if not row:
        return fail(404, "机器码不存在")
    row.note = (payload.note or "").strip() or default_machine_note(machine_code)
    db.commit()
    db.refresh(row)
    return ok(_machine_out(row), message="备注已保存")


@router.post("/client-machines/{machine_code}/revoke")
def revoke_client_machine(
    machine_code: str,
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    row = db.execute(
        select(ClientMachine).where(ClientMachine.machine_code == machine_code)
    ).scalar_one_or_none()
    if not row:
        return fail(404, "机器码不存在")
    row.status = "pending"
    row.approved_at = None
    db.commit()
    db.refresh(row)
    return ok(_machine_out(row), message="已取消授权")


@router.get("/system")
def system_info(
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    settings = get_settings()
    return ok(
        {
            "account_zhanghao_id": settings.account_zhanghao_id,
            "account_notes": settings.account_notes,
            "login_address": get_login_address(db),
            "require_machine_code": settings.require_machine_code,
            "require_secret": settings.require_secret,
            "upstream_base_url": settings.upstream_base_url,
            "tongji_passthrough": settings.tongji_passthrough,
            "huoqu_passthrough": settings.huoqu_passthrough,
            "login_passthrough": settings.login_passthrough,
            "fallback_passthrough": settings.fallback_passthrough,
            "service_version": "0.2.0",
        }
    )


@router.put("/system/login-address")
def update_system_login_address(
    payload: SystemLoginAddressIn,
    db: Session = Depends(get_db),
    _: dict = Depends(get_current_admin),
):
    address = (payload.login_address or "").strip()
    if not address:
        return fail(400, "登录地址不能为空")
    set_login_address(db, address)
    return ok({"login_address": address}, message="登录地址已保存")
