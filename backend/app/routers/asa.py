"""
模拟 AA.exe (Chuanqi v1.0.6.6) 调用的 /ASA/*.php 接口。

闭环已实现:
  「开始打印」按钮  -> POST /ASA/zuixin_dayin.php   -> 入库 print_history
  「历史」按钮     -> POST /ASA/huoqulishiliebiao.php -> 查询 print_history
  历史窗口删除     -> POST /ASA/zuixin_shanchulishi.php -> 改写 delete_type='1'

其它 /ASA/*.php (合买/统计/查询用户/...) 仍由 asa_fallback() 兜底, 等用到时实装。
"""

from __future__ import annotations

import json
import logging
import re
import secrets
from datetime import datetime
from itertools import combinations_with_replacement, permutations, product
from math import comb
from typing import Any
from urllib.parse import parse_qsl

import httpx
from fastapi import APIRouter, Depends, Form, Request
from sqlalchemy import Integer, cast, func, or_, select
from sqlalchemy.exc import IntegrityError
from sqlalchemy.orm import Session
from starlette.responses import Response

log = logging.getLogger("asa")

from ..config import get_settings
from ..database import get_db
from ..datetime_utils import app_now
from ..history_query import history_filters_from_asa, to_int as _to_int
from ..models import PrintHistory, PeriodStats
from ..responses import GBKJSONResponse as JSONResponse, fix_aa_utf8, fix_aa_form
from ..security import is_machine_code_authorized, record_client_machine, verify_request
from ..system_settings import get_login_address, set_login_address

router = APIRouter(prefix="/ASA", tags=["ASA"])

# 历史弹窗翻页由客户端本地完成(服务端一次性返回全部记录), 此处保留仅作语义参考。
PAGE_SIZE = 10

# baocundizhi 保存的网点地址, key = "{Machine_code}:{zhanghao_id}"
_saved_addresses: dict[str, str] = {}


def _now_str() -> str:
    return app_now().strftime("%Y-%m-%d %H:%M:%S")


async def _passthrough(php_name: str, raw: bytes, request: Request) -> Response:
    """把原始请求体原样转发原版云端并回传(配合 asa-debug 中间件抓真实请求+响应)。"""
    settings = get_settings()
    url = f"{settings.upstream_base_url.rstrip('/')}/ASA/{php_name}.php"
    headers = {
        "Content-Type": request.headers.get(
            "content-type", "application/x-www-form-urlencoded; Charset=UTF-8"
        ),
        "User-Agent": request.headers.get("user-agent", "Mozilla/4.0"),
    }
    try:
        async with httpx.AsyncClient(timeout=15) as client:
            up = await client.post(url, content=raw, headers=headers)
    except httpx.HTTPError as exc:
        log.warning("passthrough -> %s FAILED: %s", url, exc)
        return _err(f"upstream forward failed: {exc}")
    log.info("passthrough /ASA/%s.php -> status=%d bytes=%d", php_name, up.status_code, len(up.content))
    return Response(
        content=up.content,
        status_code=up.status_code,
        media_type=up.headers.get("content-type", "application/json;charset=utf-8"),
    )


def _err(msg: str) -> JSONResponse:
    return JSONResponse({
        "status": "0",
        "msg": msg,
        "price": 0,
        "Sale_time": _now_str(),
        "combination_price": [],
        "combination_zuigaopei": [],
        "data": [],
    })


_HEX_CHARS = "0123456789ABCDEF"
_STRING_CODE_RE = re.compile(r"^[0-9A-F]{4}(?:-[0-9A-F]{4}){6}$")


def _gen_ticket_code() -> str:
    """4 段 8 字符 hex, 大写, '-' 连接 (样例 B679576F-BF41899D-F63572FB-C625B419)。"""
    return "-".join(secrets.token_hex(4).upper() for _ in range(4))


def _gen_string_code() -> str:
    """7 段 4 字符 hex, 大写, '-' 连接; 与 ASA.exe / Qt 客户端 randomHexGroups 一致。"""
    return "-".join(
        "".join(secrets.choice(_HEX_CHARS) for _ in range(4))
        for _ in range(7)
    )


def _resolve_string_code(raw: str) -> str:
    """客户端上传优先; 空或格式不对时用与旧版一致的随机串码兜底。"""
    normalized = (raw or "").strip().upper()
    if _STRING_CODE_RE.fullmatch(normalized):
        return normalized
    if normalized:
        log.warning("invalid String_code %r, regenerating", raw)
    return _gen_string_code()


def _gen_combination_id(now: datetime, combination_type: str) -> str:
    """样例(对齐云端): DB_20260528190757100102 / LB_20260528131048565010
    前缀 DB_ 单注/复式, LB_ 合买; 后接 yyyyMMddHHmmss + 8 位随机数 (总长 25)。"""
    prefix = "LB_" if combination_type in ("1", "2") else "DB_"
    # 抓包确认: 云端 combination_id = 前缀 + 14位时间 + 8位随机, 总长 25(LB_/DB_ 一致)。
    # 客户端按固定长度读 combination_id, 之前我们用 10 位随机(总长 27)过长, 导致合买行
    # 按 id 查不到 combination_price/combination_zuigaopei 字典 -> 最高赔=0 且右键菜单不出。
    return prefix + now.strftime("%Y%m%d%H%M%S") + f"{secrets.randbelow(10**8):08d}"


def build_history_row(h: PrintHistory) -> dict[str, Any]:
    """ORM 行 -> 服务器原生格式的一条记录(字段顺序对齐)。"""
    row: dict[str, Any] = {
        "ID": h.server_id,
        "zhanghao_id": h.zhanghao_id,
        "zhanghao_appid": h.zhanghao_appid,
        "Ticket_code": h.ticket_code,
        "String_code": h.string_code,
        "cash_price": h.cash_price,
        "Winning_numbers": h.winning_numbers,
        "print_type": h.print_type,
        "serial_number": h.serial_number,
        "Sale_time": h.sale_time.strftime("%Y-%m-%d %H:%M:%S"),
        "Machine_code": h.machine_code,
        "Create_time": h.create_time.strftime("%Y-%m-%d %H:%M:%S"),
        "Update_time": h.update_time.strftime("%Y-%m-%d %H:%M:%S"),
        "playing": fix_aa_utf8(h.playing),
        "price": h.price,
        "code": h.code,
        "combination_type": h.combination_type,
        "combination_id": h.combination_id,
        "combination_share": h.combination_share,
        "activity": h.activity,
        "notes": h.notes,
        "calculate": h.calculate,
    }
    nums = h.numbers or []
    for i in range(31):
        row[f"number{i + 1}"] = nums[i] if i < len(nums) else ""
    # 云端语义: delete_type="1" 表示该记录"可管理"(当期, 右键可加购/删除), "0"=不可管理。
    # 我们内部 delete_type 列是软删除墓碑(1=已删, 查询已过滤掉), 能走到这里的都是存活记录,
    # 故对外一律输出 "1"; 否则客户端不显示合买行的右键加购/删除菜单, 最高赔也不计算。
    row["delete_type"] = "1"

    # 合买记录(combination_type != "0"): 始终带这两个字段(未加购为 null,
    #   加购后为已卖金额/份数字符串), 与原版云端一致; 普通记录则不出现。
    if h.combination_type and h.combination_type != "0":
        row["combination_price"] = h.combination_price or None
        row["combination_mun"] = h.combination_mun or None
    else:
        if h.combination_price:
            row["combination_price"] = h.combination_price
        if h.combination_mun:
            row["combination_mun"] = h.combination_mun
    return row


# ---------------------------------------------------------------------------
# 「历史」查询
# ---------------------------------------------------------------------------

def _parse_playing_list(raw: str) -> list[str]:
    """统计快乐8 会传 playing_list=[\"选二复式\",...] (JSON 数组, UTF-8)。
    解析成玩法名列表; 兼容逗号分隔的退化写法。空/非法则返回空列表(=不按玩法过滤)。"""
    if not raw:
        return []
    raw = raw.strip()
    try:
        arr = json.loads(raw)
        if isinstance(arr, list):
            return [str(x).strip() for x in arr if str(x).strip()]
    except (json.JSONDecodeError, TypeError):
        pass
    return [p.strip() for p in raw.strip("[]").split(",") if p.strip()]


@router.post("/huoqulishiliebiao.php")
async def huoqulishiliebiao(request: Request, db: Session = Depends(get_db)):
    """
    「历史」查询。用 request.body() 手动解析(不声明 Form()), 这样:
      1) huoqu_passthrough=True 时可原样转发云端抓真实合买行 JSON;
      2) body 直接按 UTF-8 解, 中文(playing_list)无需再 fix_aa_utf8。
    """
    raw = await request.body()
    settings = get_settings()
    if settings.huoqu_passthrough:
        return await _passthrough("huoqulishiliebiao", raw, request)

    fields = dict(parse_qsl(raw.decode("utf-8", "replace"), keep_blank_values=True))
    ok, why = verify_request(fields)
    if not ok:
        return _err(why)

    Machine_code = fields.get("Machine_code", "")
    code = fields.get("code", "")
    zhanghao_id = fields.get("zhanghao_id", "0")
    combination_type = fields.get("combination_type", "2")
    try:
        page = int(fields.get("page", "1") or 1)
    except ValueError:
        page = 1
    hemai_list = fields.get("hemai_list", "")
    playing_names = _parse_playing_list(fields.get("playing_list", ""))

    # 构建共享过滤条件列表，供聚合查询和分页查询复用
    filters = [
        PrintHistory.machine_code == Machine_code,
        PrintHistory.delete_type != "1",
    ]
    if code:
        filters.append(PrintHistory.code == code)
    if zhanghao_id and zhanghao_id != "0":
        filters.append(PrintHistory.zhanghao_id == zhanghao_id)
    # combination_type=2 = 不过滤; 其它值按字面过滤
    if combination_type and combination_type != "2":
        filters.append(PrintHistory.combination_type == combination_type)
    # 统计快乐8: 按玩法清单过滤 (playing 精确命中清单内任意一项)
    if playing_names:
        filters.append(PrintHistory.playing.in_(playing_names))

    base_q = select(PrintHistory).where(*filters)

    # 取全量(本机当期量级很小), 在内存里把「合买」按 combination_id 折叠成一行后再分页。
    # 折叠规则: 散票每行独立成一个单元; 合买同一 combination_id 的多行(=多张彩票)合成一个单元,
    #   代表行取最早提交的那张(号码列展示第一张), 金额列改为整组票面合计。
    all_rows = db.execute(base_q.order_by(PrintHistory.sale_time.desc())).scalars().all()

    def _price_int(v) -> int:
        try:
            return int(v or 0)
        except (TypeError, ValueError):
            return 0

    def _is_hemai(r: PrintHistory) -> bool:
        return bool(r.combination_type and r.combination_type != "0")

    # 按首次出现顺序(sale_time desc)收集单元; 合买聚合其全部成员。
    unit_order: list[tuple[str, str]] = []
    san_rows: dict[str, PrintHistory] = {}
    combo_members: dict[str, list[PrintHistory]] = {}
    for r in all_rows:
        if _is_hemai(r):
            if r.combination_id not in combo_members:
                unit_order.append(("combo", r.combination_id))
                combo_members[r.combination_id] = []
            combo_members[r.combination_id].append(r)
        else:
            unit_order.append(("san", r.server_id))
            san_rows[r.server_id] = r

    # 外层 price = 满足过滤条件的「已卖」总额(分): 散票=price; 合买=combination_price(每个组合计一次)。
    total_price = 0
    for r in san_rows.values():
        total_price += _price_int(r.price)
    for members in combo_members.values():
        total_price += _price_int(members[0].combination_price)

    # 合买总票面/最高赔(key=combination_id), 供客户端合买行的「金额/最高赔」列与右键菜单使用。
    combo_total_price: dict[str, int] = {}
    combination_zuigaopei_map: dict[str, int] = {}
    for cid, members in combo_members.items():
        total = 0
        for m in members:
            total += _price_int(m.price)
        combo_total_price[cid] = total
        combination_zuigaopei_map[cid] = _hemai_combo_zuigaopei_fen(members)

    combination_price_map = dict(combo_total_price)

    # 逆向旧版 ASA.exe: 历史弹窗的翻页是「客户端本地分页」——服务端一次性返回全部记录,
    # 客户端自己按每页 ~10 条切分显示(抓包里客户端只会发 page=1, 从不请求 page=2),
    # 且客户端按服务端返回顺序原样渲染、自己不再排序。
    # 因此「合买置顶」直接在服务端排好序即可: 合买单元全部排到散票前面, 组内各自保持 sale_time 倒序。
    combo_units = [u for u in unit_order if u[0] == "combo"]
    san_units = [u for u in unit_order if u[0] == "san"]
    page_units = combo_units + san_units

    data: list[dict] = []
    for kind, key in page_units:
        if kind == "san":
            data.append(build_history_row(san_rows[key]))
            continue
        members = combo_members[key]
        # 代表行取最早提交(号码列=第一张); 金额列改为整组票面合计。
        rep = min(members, key=lambda m: (m.sale_time, _price_int(m.server_id)))
        row = build_history_row(rep)
        row["price"] = str(combo_total_price[key])
        data.append(row)

    log.info("huoqulishiliebiao mc=%s code=%s zh=%s ct=%s page=%d playing_list=%s hemai_list=%s "
             "-> %d units (%d 合买 of %d rows)",
             Machine_code, code, zhanghao_id, combination_type, page,
             playing_names or "-", hemai_list or "-", len(page_units),
             len(combo_members), len(all_rows))

    return JSONResponse({
        "status": "1",
        "msg": "获取成功",
        "price": total_price,
        "Sale_time": _now_str(),
        "combination_price": combination_price_map or [],
        "combination_zuigaopei": combination_zuigaopei_map or [],
        "data": data,
    })


# ---------------------------------------------------------------------------
# 「开始打印」-> 入库
# ---------------------------------------------------------------------------

def _parse_number_data(raw: str, form_fallback) -> list[str]:
    """AA 实际发的是 number_data=[\"1\",\"2\",...] (JSON 数组), 这里解析。
    兼容旧版可能用的 number1..number31 分散字段。"""
    if raw:
        try:
            arr = json.loads(raw)
            if isinstance(arr, list):
                nums = [str(x) for x in arr]
                while nums and nums[-1] == "":
                    nums.pop()
                return nums
        except (json.JSONDecodeError, TypeError):
            pass
    nums: list[str] = []
    for i in range(1, 32):
        nums.append(str(form_fallback.get(f"number{i}", "")))
    while nums and nums[-1] == "":
        nums.pop()
    return nums


def _parse_dt(s: str, fallback: datetime) -> datetime:
    if not s:
        return fallback
    for fmt in (
        "%Y-%m-%d %H:%M:%S",
        "%Y-%m-%d %H:%M",
        "%Y/%m/%d %H:%M:%S",
        "%Y/%m/%d-%H:%M:%S",  # 修补版/AA 客户端主页销售时间格式
    ):
        try:
            return datetime.strptime(s, fmt)
        except ValueError:
            continue
    return fallback


def _next_serial(db: Session, machine_code: str, target_date: datetime) -> str:
    last = db.execute(
        select(func.max(cast(PrintHistory.serial_number, Integer)))
        .where(PrintHistory.machine_code == machine_code)
        .where(func.date(PrintHistory.sale_time) == target_date.date())
    ).scalar() or 0
    return str(int(last) + 1)


@router.post("/zuixin_dayin.php")
async def zuixin_dayin(
    request: Request,
    Machine_code: str = Form(""),
    code: str = Form(""),
    playing: str = Form(""),
    price: str = Form("0"),
    # 下面这些是 AA 客户端 *自己生成并上传* 的字段, 服务端直接落库
    serial_number: str = Form(""),
    Sale_time: str = Form(""),
    Ticket_code: str = Form(""),
    String_code: str = Form(""),
    number_data: str = Form(""),
    Winning_numbers: str = Form(""),
    cash_price: str = Form(""),
    calculate: str = Form("1"),
    activity: str = Form(""),
    # 下面是 AA 不传, 服务端兜底
    combination_type: str = Form("0"),
    combination_id: str = Form(""),
    combination_share: str = Form("1000"),
    combination_price: str = Form(""),
    combination_mun: str = Form(""),
    notes: str = Form(""),
    print_type: str = Form("3"),
    zhanghao_id: str = Form(""),
    zhanghao_appid: str = Form(""),
    db: Session = Depends(get_db),
):
    """
    主页「开始打印」按钮 -> AA.exe POST 一条订单到这里。

    AA 真实请求样例 (从 logs/net-*.log 抓出):
        Machine_code=... &playing=3D单选 &price=200 &code=2026142
        &serial_number=64
        &Sale_time=2026-05-31 23:58:59
        &Ticket_code=B667739C-DA21635B-F50486CF-D928F957
        &String_code=F570-3B50-B72B-B57F-A06F-A14E-B25F
        &number_data=["1","1","1","1","","",...""]
        &Winning_numbers=第2026141期开奖号码 : 3 9 7
        &activity= &calculate=1 &cash_price=

    票码/字符码/流水号/Sale_time 都是客户端自己生成的, 服务端只持久化。
    """
    form = await request.form()
    # secret 校验用的是 latin-1 解码后的原 form (跟客户端 hash 计算一致)
    ok, why = verify_request({k: str(v) for k, v in form.items()})
    if not ok:
        log.warning("zuixin_dayin auth fail: %s", why)
        return JSONResponse({"status": "0", "msg": why, "data": {}})

    # 修复 starlette 用 latin-1 解码 UTF-8 字节的污染, 中文字段恢复成正常 Unicode
    playing         = fix_aa_utf8(playing)
    Winning_numbers = fix_aa_utf8(Winning_numbers)
    activity        = fix_aa_utf8(activity)
    notes           = fix_aa_utf8(notes)
    form_fixed      = fix_aa_form(form)

    now = app_now()
    sale_time = _parse_dt(Sale_time, now)
    numbers = _parse_number_data(number_data, form_fixed)

    # 客户端传值优先; 没传则服务端兜底生成 (主要兼容用 curl 直接调试)
    serial = serial_number or _next_serial(db, Machine_code, sale_time)
    tcode  = Ticket_code   or _gen_ticket_code()
    scode  = _resolve_string_code(String_code)
    cid    = combination_id or _gen_combination_id(now, combination_type)

    # 客户端 zuixin_dayin 不传 zhanghao_id; 用登录账号 id(默认 0)入库, 与合买一致。
    account_id = get_settings().account_zhanghao_id
    row = PrintHistory(
        server_id="",
        machine_code=Machine_code,
        zhanghao_id=zhanghao_id if zhanghao_id not in ("", "0") else account_id,
        zhanghao_appid=zhanghao_appid,
        ticket_code=tcode,
        string_code=scode,
        cash_price=cash_price,
        winning_numbers=Winning_numbers,
        print_type=print_type,
        serial_number=serial,
        sale_time=sale_time,
        create_time=now,
        update_time=now,
        playing=playing,
        price=price,
        code=code,
        combination_type=combination_type,
        combination_id=cid,
        combination_share=combination_share,
        combination_price=combination_price,
        combination_mun=combination_mun,
        activity=activity,
        notes=notes,
        calculate=calculate,
        numbers=numbers,
        delete_type="0",
        raw_json=form_fixed,
    )
    db.add(row)
    try:
        db.flush()
    except IntegrityError:
        # combination_id 唯一冲突 = 同一票重复打印, 幂等返回已有
        db.rollback()
        existing = db.execute(
            select(PrintHistory).where(PrintHistory.combination_id == cid)
        ).scalar_one_or_none()
        if existing:
            log.info("zuixin_dayin dup combination_id=%s -> ID=%s", cid, existing.server_id)
            return JSONResponse({
                "status": "1",
                "msg": "打印成功",
                "ID": existing.server_id,
                "serial_number": existing.serial_number,
                "Ticket_code": existing.ticket_code,
                "String_code": existing.string_code,
                "Sale_time": existing.sale_time.strftime("%Y-%m-%d %H:%M:%S"),
                "data": build_history_row(existing),
            })
        return JSONResponse({"status": "0", "msg": "duplicate combination_id", "data": {}})

    row.server_id = str(700000 + row.id)
    db.commit()
    db.refresh(row)

    log.info("zuixin_dayin OK ID=%s serial=%s code=%s playing=%s price=%s",
             row.server_id, serial, code, playing, price)

    return JSONResponse({
        "status": "1",
        "msg": "打印成功",
        "ID": row.server_id,
        "serial_number": serial,
        "Ticket_code": tcode,
        "String_code": scode,
        "Sale_time": sale_time.strftime("%Y-%m-%d %H:%M:%S"),
        "data": build_history_row(row),
    })


# ---------------------------------------------------------------------------
# 「合买打印」dayinhemai.php -- 本地实装(已脱离云端)
# ---------------------------------------------------------------------------

@router.post("/dayinhemai.php")
async def dayinhemai(request: Request, db: Session = Depends(get_db)):
    """
    「合买」打印: 客户端把「合买选号」购物车里的若干注一次性提交。
    加入合买 / 合买选号列表 / 清空 都是客户端本地购物车, 不走服务端;
    只有点「打印」才 POST 到这里(抓包确认整套合买流程仅此一个服务端接口)。

    请求(form, UTF-8, 未 url-encode):
      data=[{code,price,playing,number_data:[...31],serial_number,
             Ticket_code,String_code,Sale_time,activity}, ...]
      &combination_share=1000
      &Winning_numbers=第2026142期开奖号码: 8 9 4
    响应(原版): {"status":"1","Printing":"1","msg":"打印成功"}

    一次打印 =「一个合买」: 购物车里点了几次「加入合买」就有几张彩票(entries), 它们各自
    落一行 print_history, 但共用同一个 combination_id(combination_type=1)。这样:
      - 「打印历史」按 combination_id 折叠成一行(huoqulishiliebiao 实现折叠);
      - 点开该行 ->「合买详情」按 combination_id 展开成多行(piliangchaid 返回全部 entries);
      - 右键「加购/删除」作用在这个 combination_id 的整组上。
    注意: combination_id 不再唯一(同一合买多行共用), 见 models.py / 迁移脚本。
    """
    raw = await request.body()
    fields = dict(parse_qsl(raw.decode("utf-8", "replace"), keep_blank_values=True))
    ok, why = verify_request(fields)
    if not ok:
        log.warning("dayinhemai auth fail: %s", why)
        return JSONResponse({"status": "0", "msg": why})

    machine_code = fields.get("Machine_code", "")
    combination_share = fields.get("combination_share", "1000")
    winning_numbers = fix_aa_utf8(fields.get("Winning_numbers", ""))
    account_id = get_settings().account_zhanghao_id

    try:
        entries = json.loads(fields.get("data", "") or "[]")
    except (json.JSONDecodeError, TypeError):
        entries = []
    entries = [e for e in entries if isinstance(e, dict)] if isinstance(entries, list) else []
    if not entries:
        log.warning("dayinhemai empty/invalid data mc=%s", machine_code)
        return JSONResponse({"status": "0", "msg": "empty data"})

    now = app_now()
    # 整次打印共用一个 combination_id(本次合买的分组键)。
    combo_id = _gen_combination_id(now, "1")
    saved_ids: list[str] = []

    for e in entries:
        nd = e.get("number_data", [])
        if isinstance(nd, list):
            numbers = [str(x) for x in nd]
            while numbers and numbers[-1] == "":
                numbers.pop()
        else:
            numbers = _parse_number_data(str(nd), {})

        sale_time = _parse_dt(str(e.get("Sale_time", "")), now)
        row = PrintHistory(
            server_id="",
            machine_code=machine_code,
            zhanghao_id=account_id,
            zhanghao_appid="",
            ticket_code=str(e.get("Ticket_code", "")) or _gen_ticket_code(),
            string_code=_resolve_string_code(str(e.get("String_code", ""))),
            cash_price="",
            winning_numbers=winning_numbers,
            print_type="3",
            serial_number=str(e.get("serial_number", "")) or _next_serial(db, machine_code, sale_time),
            sale_time=sale_time,
            create_time=now,
            update_time=now,
            playing=fix_aa_utf8(str(e.get("playing", ""))),
            price=str(e.get("price", "0")),
            code=str(e.get("code", "")),
            combination_type="1",
            combination_id=combo_id,
            combination_share=combination_share,
            combination_price="",
            combination_mun="",
            activity=fix_aa_utf8(str(e.get("activity", ""))),
            notes="",
            calculate="1",
            numbers=numbers,
            delete_type="0",
            raw_json=e,
        )
        db.add(row)
        db.flush()
        row.server_id = str(700000 + row.id)
        saved_ids.append(row.server_id)

    db.commit()
    log.info("dayinhemai OK mc=%s entries=%d -> 1 combo cid=%s ids=%s",
             machine_code, len(entries), combo_id, ",".join(saved_ids) or "-")

    return JSONResponse({"status": "1", "Printing": "1", "msg": "打印成功"})


# ---------------------------------------------------------------------------
# 历史窗口里删除一条记录
# ---------------------------------------------------------------------------

@router.post("/zuixin_shanchulishi.php")
async def zuixin_shanchulishi(
    request: Request,
    Machine_code: str = Form(""),
    ID: str = Form(""),
    id: str = Form(""),
    combination_id: str = Form(""),
    db: Session = Depends(get_db),
):
    # 抓包确认: 客户端右键删除发的是小写 id=<server_id>(不是 ID); 两者都兼容。
    form = await request.form()
    ok, why = verify_request({k: str(v) for k, v in form.items()})
    if not ok:
        return JSONResponse({"status": "0", "msg": why})

    server_id = ID or id
    q = select(PrintHistory).where(PrintHistory.machine_code == Machine_code)
    if combination_id:
        # 合买: 一个 combination_id 可能对应多行(多张彩票), 整组一起软删。
        q = q.where(PrintHistory.combination_id == combination_id)
    elif server_id:
        q = q.where(PrintHistory.server_id == server_id)
    else:
        return JSONResponse({"status": "0", "msg": "missing ID/combination_id"})

    rows = db.execute(q).scalars().all()
    if not rows:
        return JSONResponse({"status": "0", "msg": "record not found"})

    now = app_now()
    for row in rows:
        row.delete_type = "1"
        row.update_time = now
    db.commit()
    log.info("zuixin_shanchulishi OK mc=%s server_id=%s combination_id=%s rows=%d",
             Machine_code, server_id, combination_id, len(rows))
    return JSONResponse({"status": "1", "msg": "删除成功"})


@router.post("/hemaishanchu.php")
async def hemaishanchu(
    request: Request,
    Machine_code: str = Form(""),
    ID: str = Form(""),
    id: str = Form(""),
    combination_id: str = Form(""),
    db: Session = Depends(get_db),
):
    """合买记录删除: 客户端在合买行右键「删除」走此接口(普通行走 zuixin_shanchulishi)。
    与普通删除同样做软删除(delete_type 列置 1, 列表查询已过滤)。"""
    form = await request.form()
    ok, why = verify_request({k: str(v) for k, v in form.items()})
    if not ok:
        return JSONResponse({"status": "0", "msg": why})

    server_id = ID or id
    q = select(PrintHistory).where(PrintHistory.machine_code == Machine_code)
    if combination_id:
        # 合买整组(同一 combination_id 的多张彩票)一起软删。
        q = q.where(PrintHistory.combination_id == combination_id)
    elif server_id:
        q = q.where(PrintHistory.server_id == server_id)
    else:
        return JSONResponse({"status": "0", "msg": "missing ID/combination_id"})

    rows = db.execute(q).scalars().all()
    if not rows:
        return JSONResponse({"status": "0", "msg": "合买记录不存在"})

    now = app_now()
    for row in rows:
        row.delete_type = "1"
        row.update_time = now
    db.commit()
    log.info("hemaishanchu OK mc=%s server_id=%s combination_id=%s rows=%d",
             Machine_code, server_id, combination_id, len(rows))
    return JSONResponse({"status": "1", "msg": "删除成功"})


# ---------------------------------------------------------------------------
# 合买记录右键「加购」zuixin_hemaijiagou.php -- 本地实装
# ---------------------------------------------------------------------------

@router.post("/zuixin_hemaijiagou.php")
async def zuixin_hemaijiagou(request: Request, db: Session = Depends(get_db)):
    """
    合买行右键「加购」: 给某条合买追加认购份数。

    抓包真实请求: id=<server_id>&combination_id=LB_xxx&mun=<本次加购份数>&notes=<客户>
    抓包真实响应: {"status":"1","msg":"已加购"}

    accounting(与原版云端一致):
      combination_mun  累加认购份数;
      combination_price = round(price * combination_mun / combination_share)  已卖金额(分)
        (验证: 4600*200/3300≈279, 11800*100/4000=295, 均与云端吻合)
    """
    raw = await request.body()
    fields = dict(parse_qsl(raw.decode("utf-8", "replace"), keep_blank_values=True))
    ok, why = verify_request(fields)
    if not ok:
        return JSONResponse({"status": "0", "msg": why})

    machine_code = fields.get("Machine_code", "")
    combination_id = fields.get("combination_id", "")
    server_id = fields.get("id", "")
    try:
        add_mun = int(fields.get("mun", "0") or 0)
    except ValueError:
        add_mun = 0

    q = select(PrintHistory).where(PrintHistory.machine_code == machine_code)
    if combination_id:
        # 合买整组(同一 combination_id 的多张彩票)共享认购份数/已卖金额。
        q = q.where(PrintHistory.combination_id == combination_id)
    elif server_id:
        q = q.where(PrintHistory.server_id == server_id)
    else:
        return JSONResponse({"status": "0", "msg": "缺少 combination_id/id"})

    rows = db.execute(q.order_by(PrintHistory.sale_time)).scalars().all()
    if not rows:
        return JSONResponse({"status": "0", "msg": "合买记录不存在"})

    def _to_int(v: str) -> int:
        try:
            return int(v or 0)
        except (TypeError, ValueError):
            return 0

    # 认购份数累加(整组共享, 取已有的最大值即当前组合份数); 已卖金额按整组票面合计折算。
    new_mun = max((_to_int(r.combination_mun) for r in rows), default=0) + add_mun
    total_price = sum(_to_int(r.price) for r in rows)
    share = _to_int(rows[0].combination_share)
    sold = round(total_price * new_mun / share) if share else 0

    # combination_mun / combination_price 在整组每一行上冗余存同一份(折叠/详情读任意一行都一致)。
    notes = fix_aa_utf8(fields.get("notes", ""))
    now = app_now()
    for row in rows:
        row.combination_mun = str(new_mun)
        row.combination_price = str(sold)
        if notes:
            row.notes = notes
        row.update_time = now
    db.commit()

    log.info("zuixin_hemaijiagou mc=%s cid=%s id=%s rows=%d +mun=%d -> mun=%d total=%d sold=%d",
             machine_code, combination_id, server_id, len(rows), add_mun, new_mun, total_price, sold)
    return JSONResponse({"status": "1", "msg": "已加购"})


# ---------------------------------------------------------------------------
# 「统计3D」tongji.php -- 本地实装(已脱离云端)
# ---------------------------------------------------------------------------

# 3D 单注最高奖金(单位: 分; 福彩3D 单注 2 元):
#   直选/单选 1040 元、组选三 346 元、组选六/组选 173 元
ZHU_PRICE_FEN = 200
PRIZE_FEN_3D: list[tuple[str, int]] = [
    ("直选", 104000),
    ("单选", 104000),
    ("组三", 34600),
    ("组选三", 34600),
    ("组六", 17300),
    ("组选六", 17300),
    ("组选", 17300),
]


# 逆向 ASA.exe 确认: 「3D组选复式」面板里的 单选单复式 / 单选双复式 入库时 playing
# 字段不带 "3D" 前缀(与同面板的 3D组三复式 / 3D组六复式 不同)。统计3D 必须把这两个
# 也算作 3D 玩法, 否则会被 playing LIKE '3D%' 过滤掉, 号码组合排列无法显示。
PLAY_3D_NO_PREFIX: tuple[str, ...] = ("单选单复式", "单选双复式")

# 3D 胆拖系玩法(panel "3D胆拖")名字都不带 3D 前缀, 需显式列出纳入统计3D。
# 不能用 LIKE '%胆拖%' 匹配 —— 快乐8 的「选五胆拖」也含"胆拖", 会被误并进 3D 统计。
PLAY_3D_DANTUO: tuple[str, ...] = (
    "单选全胆拖", "组选全胆拖", "组三胆拖", "组六胆拖", "组三单选胆拖", "组六单选胆拖",
)


def _short_play_3d(playing: str) -> str:
    p = (playing or "").strip()
    if p.startswith("3D"):
        p = p[2:]
    return p or "单选"


def _prize_fen_3d(short_play: str) -> int:
    for key, fen in PRIZE_FEN_3D:
        if key in short_play:
            return fen
    return 104000  # 兜底按直选


# 玩法类别: 决定开奖号匹配方式与单注奖金。
#   DIRECT(单选/直选)   = 顺序完全一致;        单注 1040 元
#   GROUP3(组三/组选三) = 任意顺序 + 两位重复;  单注 346  元
#   GROUP6(组六/组选)   = 任意顺序(三位不同);   单注 173  元
DIRECT, GROUP3, GROUP6 = "direct", "group3", "group6"
_CATEGORY_PRIZE_FEN = {DIRECT: 104000, GROUP3: 34600, GROUP6: 17300}
_CATEGORY_ORDER = {DIRECT: 0, GROUP3: 1, GROUP6: 2}

K8_PICK_TEXT = {"一": 1, "二": 2, "三": 3, "四": 4, "五": 5, "六": 6, "七": 7, "八": 8, "九": 9, "十": 10}
K8_TOP_PRIZE_FEN = {
    1: 460,
    2: 1900,
    3: 5300,
    4: 10000,
    5: 100000,
    6: 300000,
    7: 1000000,
    8: 5000000,
    9: 30000000,
    10: 500000000,
}

# 散票(非合买)单票赔付打折: 统计3D 里, 按「每张票」在该开奖号下的应赔判断 ——
# 单张散票应赔超过阈值则该票打折后再汇总(合买票不打折)。combination_type == "0" 视为散票。
# 应赔单位为分, 阈值 1_000_000 分 = 1 万元。
SANPIAO_DISCOUNT_THRESHOLD_FEN = 1_000_000
SANPIAO_DISCOUNT_RATE = 0.8


def _category_3d(short_play: str) -> str:
    if "组三" in short_play:
        return GROUP3
    if "组六" in short_play or "组选" in short_play:
        return GROUP6
    return DIRECT


def _distinct_perms(triple: tuple[str, str, str]) -> list[tuple[str, str, str]]:
    """三位号码的全部不重复排列(组选: 三位不同=6 种, 组三: 两位重复=3 种)。"""
    seen: set[tuple[str, str, str]] = set()
    out: list[tuple[str, str, str]] = []
    for p in permutations(triple):
        if p not in seen:
            seen.add(p)
            out.append(p)
    return out


def _group_combos(digits: list[str], cat: str) -> list[tuple[str, str, str]]:
    """复式/胆拖: 把候选数字池拆成若干"中奖组合"(每个为 3 位号码集合)。

    组六: 任取 3 个不同数字 (C(n,3)); 组三: 选一个重复位 A 和一个单位 B 得 AAB。
    """
    uniq = sorted({d for d in digits if d.isdigit()})
    combos: list[tuple[str, str, str]] = []
    if cat == GROUP3:
        for a in uniq:
            for b in uniq:
                if a != b:
                    combos.append((a, a, b))
    else:  # GROUP6 / 兜底
        n = len(uniq)
        for i in range(n):
            for j in range(i + 1, n):
                for k in range(j + 1, n):
                    combos.append((uniq[i], uniq[j], uniq[k]))
    return combos


def _expand_dantuo_3d(h: PrintHistory, short: str, cat: str) -> list[tuple[str, str, int, str]]:
    """3D 胆拖展开。号码布局(逆向自原版抓包, panel 3 = 2 胆 + 9 拖 + 倍数):
        number1..number2   = 胆码(可空)
        number3..number11  = 拖码(可空)
        number12           = 倍数
    例(单选全胆拖, 胆=1 拖=2,3,4 倍=2): number_data=["1","","2","3","4",...,"2",...]。

    候选开奖号生成规则: 号码池 pool = 胆 ∪ 拖, 中奖组合必须包含全部胆码。
      单选全胆拖(DIRECT): pool 内所有"有序三位"(位置可重复)且含全部胆码。
        验证: 胆{1}拖{2,3,4} -> 4^3-3^3=37 组合, ×倍2×200 = 14800 = 抓包 price。
      组选全胆拖: 组六(三位互异) + 组三(两位重复 AAB) + 豹子(三位相同) 全部形态,
        各无序组合含全部胆码后展开为不重复排列。
        验证: 胆{1}拖{2,3,4,5} -> 6 组六 + 8 组三 + 1 豹子 = 15 注, ×2元 = 30元(抓包金额)。
      组三胆拖/组六胆拖(及其单选变体): 按各自单一结构取无序组合(含全部胆码)后展开排列。
    """
    nums = [str(x) for x in (h.numbers or [])]
    dan = [d for d in nums[0:2] if d.isdigit()]
    tuo = [d for d in nums[2:11] if d.isdigit()]
    multi_raw = nums[11] if len(nums) > 11 else ""
    try:
        zhu = int(multi_raw) if multi_raw else 1
    except ValueError:
        zhu = 1

    pool = sorted(set(dan) | set(tuo))
    dan_set = set(dan)
    out: list[tuple[str, str, int, str]] = []
    if len(pool) < 3 and not dan_set:
        return out

    is_direct = "单选" in (h.playing or "")
    is_full = "全胆拖" in (h.playing or "")

    if is_full and is_direct:
        # 单选全胆拖: 有序三位 + 位置可重复, 必须含全部胆码。
        for combo in product(pool, repeat=3):
            if dan_set.issubset(combo):
                out.append((",".join(combo), DIRECT, zhu, short))
        return out

    if is_full:
        # 组选全胆拖 = 组选全形态: 组六(三位互异) + 组三(两位重复 AAB) + 豹子(三位相同),
        # 每个无序组合都必须含全部胆码, 再展开为各自的不重复排列。
        # 逆向: 胆1拖2345 -> 6 组六 + 8 组三 + 1 豹子 = 15 注, ×2元 = 30元(抓包金额)。
        # 单注奖金按命中形态: 组六 173 / 组三·豹子 346。
        seen_full: set[tuple[str, str, str]] = set()
        for combo in combinations_with_replacement(pool, 3):
            if not dan_set.issubset(set(combo)):
                continue
            shape_cat = GROUP6 if len(set(combo)) == 3 else GROUP3
            for p in _distinct_perms(combo):
                if p not in seen_full:
                    seen_full.add(p)
                    out.append((",".join(p), shape_cat, zhu, short))
        return out

    # 其余胆拖: 先按 组三(AAB) / 组六(三位互异) 结构取无序组合(含全部胆码)。
    if cat == GROUP3:
        combos = [(a, a, b) for a in pool for b in pool if a != b]
    else:
        n = len(pool)
        combos = [(pool[i], pool[j], pool[k])
                  for i in range(n) for j in range(i + 1, n) for k in range(j + 1, n)]

    seen: set[tuple[str, str, str]] = set()
    out_cat = DIRECT if is_direct else cat
    for combo in combos:
        if not dan_set.issubset(set(combo)):
            continue
        for p in _distinct_perms(combo):
            if p not in seen:
                seen.add(p)
                out.append((",".join(p), out_cat, zhu, short))
    return out


def _expand_bets_3d(h: PrintHistory) -> list[tuple[str, str, int, str]]:
    """把一条打印记录展开成 [(候选开奖号, 类别, 注数, 玩法短名), ...]。

    候选开奖号 = 若此号码开出则该注中奖的具体三位号(逗号分隔, 如 "2,3,1")。
      单选: 仅其本身一个候选(顺序敏感);
      组选/组三/组六: 该组合的全部排列, 每个排列各一行。
    这样客户端按"开奖号 == 行号码"精确命中后, 行内 playing_data 即可逐对判中奖。
    """
    nums = [str(x) for x in (h.numbers or [])]
    short = _short_play_3d(h.playing or "")
    cat = _category_3d(short)

    # 胆拖布局与复式/单式都不同(2 胆 + 9 拖 + 倍数), 单独解析。
    if "胆拖" in (h.playing or ""):
        return _expand_dantuo_3d(h, short, cat)

    # 3D复式 = 直选定位复式(按位选号), 布局与组选复式不同:
    #   number1..10=百位池, number11..20=十位池, number21..30=个位池, number31=倍数。
    #   候选开奖号 = 百×十×个 的笛卡尔积(每位独立, 跨位可重复), 各为一个直选注。
    #   例: 百{2,3,4}十{1,3,4}个{2,4,5} -> 3*3*3=27 注, ×倍×200 = 抓包 price 5400。
    # 注意不能走下面"组选复式"的单池排列逻辑(那只会取百位 3 个数做排列, 丢掉十/个位)。
    if (h.playing or "") == "3D复式":
        bai = [d for d in nums[0:10] if d.isdigit()]
        shi = [d for d in nums[10:20] if d.isdigit()]
        ge = [d for d in nums[20:30] if d.isdigit()]
        multi_raw = nums[30] if len(nums) > 30 else ""
        try:
            zhu = int(multi_raw) if multi_raw else 1
        except ValueError:
            zhu = 1
        out: list[tuple[str, str, int, str]] = []
        for a, b, c in product(bai, shi, ge):
            out.append((f"{a},{b},{c}", DIRECT, zhu, short))
        return out

    is_multi = "复式" in (h.playing or "")
    out: list[tuple[str, str, int, str]] = []

    if not is_multi:
        # 单式: number_data 按 [3 位号码 + 1 位倍数] 循环切块, 一票可含多注。
        i = 0
        while i + 2 < len(nums):
            block = nums[i:i + 3]
            if any(d == "" for d in block):
                break
            multi = nums[i + 3] if i + 3 < len(nums) else ""
            try:
                zhu = int(multi) if multi != "" else 1
            except ValueError:
                zhu = 1
            if cat == DIRECT:
                out.append((",".join(block), cat, zhu, short))
            else:
                for p in _distinct_perms((block[0], block[1], block[2])):
                    out.append((",".join(p), cat, zhu, short))
            i += 4
        return out

    # 复式/胆拖: 前导连续号码 = 数字池, 其后第一个非空值 = 倍数(原版布局: 数字在前, 倍数在 number11)。
    digits: list[str] = []
    j = 0
    while j < len(nums) and nums[j] != "":
        digits.append(nums[j])
        j += 1
    multi = ""
    while j < len(nums):
        if nums[j] != "":
            multi = nums[j]
            break
        j += 1
    try:
        zhu = int(multi) if multi != "" else 1
    except ValueError:
        zhu = 1

    if cat == DIRECT:
        # 直选(单选)复式: 顺序敏感, 故每个中奖组合按"具体三位号"逐个排列展开。
        #   单选单复式 = 三位互异(对应组六的直选版): 数字池里任取 3 个不同数字的全排列;
        #   单选双复式 = 含一对   (对应组三的直选版): {a,a,b}(a≠b) 的全部排列(AAB/ABA/BAA)。
        uniq = sorted({d for d in digits if d.isdigit()})
        if "双" in short:
            seen: set[tuple[str, str, str]] = set()
            for a in uniq:
                for b in uniq:
                    if a == b:
                        continue
                    for p in _distinct_perms((a, a, b)):
                        if p not in seen:
                            seen.add(p)
                            out.append((",".join(p), cat, zhu, short))
        else:
            for p in permutations(uniq, 3):
                out.append((",".join(p), cat, zhu, short))
        return out

    for combo in _group_combos(digits, cat):
        for p in _distinct_perms(combo):
            out.append((",".join(p), cat, zhu, short))
    return out


def _k8_pick_count(playing: str) -> int:
    m = re.match(r"选([一二三四五六七八九十])", (playing or "").strip())
    return K8_PICK_TEXT.get(m.group(1), 0) if m else 0


def _k8_ticket_zhus(h: PrintHistory, pick_count: int) -> int:
    zhu = _to_int(h.price) // ZHU_PRICE_FEN
    if zhu > 0:
        return zhu

    nums = [str(x) for x in (h.numbers or [])]
    multi_raw = nums[11] if len(nums) > 11 else "1"
    multi = _to_int(multi_raw) or 1
    selected = [d for d in nums[0:11] if d]
    if "复式" in (h.playing or "") and len(selected) >= pick_count:
        return comb(len(selected), pick_count) * multi
    return multi


def _k8_ticket_zuigaopei_fen(h: PrintHistory) -> int:
    pick_count = _k8_pick_count(h.playing or "")
    if pick_count <= 0:
        return 0
    return _k8_ticket_zhus(h, pick_count) * K8_TOP_PRIZE_FEN.get(pick_count, 0)


def _hemai_combo_zuigaopei_fen(members: list[PrintHistory]) -> int:
    """合买历史行「最高赔」基数.

    3D 按候选开奖号展开后聚合赔付, 再取最大值。这样单选复式与组选复式在同一开奖号
    上交叉命中时会一起计入, 不会把不同开奖号上的两个最大值错误相加。
    快乐8 一期开奖含 20 个号, 复式/胆拖可同时命中多注, 按票面注数乘玩法最高奖。
    展示(元/股) = combination_zuigaopei ÷ combination_share (再 × 已卖股数);
    未加购为 0。
    """
    payout_by_number: dict[str, int] = {}
    k8_total = 0
    for m in members:
        if _to_int(m.combination_mun) <= 0:
            continue
        k8_payout = _k8_ticket_zuigaopei_fen(m)
        if k8_payout > 0:
            k8_total += k8_payout
            continue
        playing = m.playing or ""
        if not (
            playing.startswith("3D")
            or playing in PLAY_3D_NO_PREFIX
            or playing in PLAY_3D_DANTUO
        ):
            continue
        seen_bets: set[tuple[str, str, str]] = set()
        for number, cat, zhu, short_play in _expand_bets_3d(m):
            if not number or zhu <= 0:
                continue
            bet_key = (number, cat, short_play)
            if bet_key in seen_bets:
                continue
            seen_bets.add(bet_key)
            prize = _CATEGORY_PRIZE_FEN.get(cat, _prize_fen_3d(short_play))
            payout_by_number[number] = payout_by_number.get(number, 0) + zhu * prize
    return k8_total + max(payout_by_number.values(), default=0)


def _normalize_winning_number(raw: str) -> str:
    """将开奖号规范化为 'd,d,d' 格式。接受 '136'/'1 3 6'/'1,3,6' 等输入。"""
    raw = (raw or "").strip()
    if not raw:
        return ""
    digits = [c for c in raw if c.isdigit()]
    if len(digits) == 3:
        return ",".join(digits)
    return raw


def _lookup_compensation(snapshot: list, winning_number: str) -> int:
    """在 tongji 快照里找到指定开奖号对应的赔付(分); 找不到返回 0。"""
    if not snapshot or not winning_number:
        return 0
    normalized = _normalize_winning_number(winning_number)
    for item in snapshot:
        if item.get("number") == normalized:
            try:
                return int(item.get("compensation_price") or 0)
            except (TypeError, ValueError):
                return 0
    return 0


@router.post("/tongji.php")
async def tongji(request: Request, db: Session = Depends(get_db)):
    """
    「统计3D」: 按当期(code)聚合本机 3D 投注, 返回原版字段格式:
      {number, number_id, serial_number, compensation_price, playing_data}
    其中 playing_data = "[玩法/注数]"(理论中奖注数汇总);
    compensation_price = 逐票实赔之和(分), 合买票按 combination_mun/combination_share 折股,
    与客户端统计详情弹窗「总赔付金额」一致。
    返回 data 按 compensation_price 降序排列(同赔付按 number 升序); 客户端原样渲染。

    设 tongji_passthrough=True 时改为转发原版云端(仅用于再次抓包核对)。

    注意: 这里只用 request.body() 手动解析, 不声明 Form() 参数 ——
    否则 FastAPI 会先把请求流读空, 之后 body() 会抛 "Stream consumed" 500。
    """
    settings = get_settings()
    raw = await request.body()

    if settings.tongji_passthrough:
        url = f"{settings.upstream_base_url.rstrip('/')}/ASA/tongji.php"
        headers = {
            "Content-Type": request.headers.get(
                "content-type", "application/x-www-form-urlencoded; Charset=UTF-8"
            ),
            "User-Agent": request.headers.get("user-agent", "Mozilla/4.0"),
        }
        try:
            async with httpx.AsyncClient(timeout=15) as client:
                up = await client.post(url, content=raw, headers=headers)
        except httpx.HTTPError as exc:
            log.warning("tongji passthrough -> %s FAILED: %s", url, exc)
            return _err(f"upstream forward failed: {exc}")
        log.info("tongji passthrough -> %s status=%d bytes=%d",
                 url, up.status_code, len(up.content))
        return Response(
            content=up.content,
            status_code=up.status_code,
            media_type=up.headers.get("content-type", "application/json;charset=utf-8"),
        )

    fields = dict(parse_qsl(raw.decode("utf-8", "replace"), keep_blank_values=True))
    ok, why = verify_request(fields)
    if not ok:
        return _err(why)

    Machine_code = fields.get("Machine_code", "")
    code = fields.get("code", "")
    zhanghao_id = fields.get("zhanghao_id", "0")
    combination_type = fields.get("combination_type", "2")

    q = (
        select(PrintHistory)
        .where(PrintHistory.machine_code == Machine_code)
        .where(PrintHistory.delete_type != "1")
        .where(or_(
            PrintHistory.playing.like("3D%"),
            PrintHistory.playing.in_(PLAY_3D_NO_PREFIX),
            PrintHistory.playing.in_(PLAY_3D_DANTUO),
        ))   # 3D 玩法(含无 3D 前缀的 单选单/双复式 与 胆拖系; 快乐8 选五胆拖不在内)
    )
    if code:
        q = q.where(PrintHistory.code == code)
    if zhanghao_id and zhanghao_id != "0":
        q = q.where(PrintHistory.zhanghao_id == zhanghao_id)
    # 与 AA.exe 一致: combination_type=2 全部, 0 散票, 1 合买; 统计窗口下拉切换时重请求。
    if combination_type and combination_type != "2":
        q = q.where(PrintHistory.combination_type == combination_type)

    rows = db.execute(q.order_by(PrintHistory.sale_time.asc())).scalars().all()

    # 聚合: key=候选开奖号 -> 该号开出时所有中奖玩法。
    #   一个号码可命中多个玩法(如 单选+组选), 全部并入同一行 playing_data;
    #   组选/组三/组六 已在 _expand_bets_3d 展开成各排列, 故每个可能开出的号都有一行。
    groups: dict[str, dict[str, Any]] = {}
    order: list[str] = []
    for h in rows:
        is_sanpiao = not (h.combination_type and h.combination_type != "0")
        for number, cat, zhu, short_play in _expand_bets_3d(h):
            if not number:
                continue
            g = groups.get(number)
            if g is None:
                g = {"plays": {}, "serials": [], "ids": [], "id_set": set(), "tickets": {}}
                groups[number] = g
                order.append(number)
            pg = g["plays"].get(short_play)
            if pg is None:
                pg = {"zhu": 0, "cat": cat}
                g["plays"][short_play] = pg
            pg["zhu"] += zhu
            t = g["tickets"].get(h.server_id)
            if t is None:
                t = {
                    "fen": 0,
                    "sanpiao": is_sanpiao,
                    "mun": _to_int(h.combination_mun) if not is_sanpiao else 0,
                    "share": _to_int(h.combination_share) if not is_sanpiao else 0,
                }
                g["tickets"][h.server_id] = t
            t["fen"] += zhu * _CATEGORY_PRIZE_FEN.get(cat, 104000)
            if h.server_id not in g["id_set"]:
                g["id_set"].add(h.server_id)
                g["ids"].append(h.server_id)
                g["serials"].append(h.serial_number)

    data = []
    for number in order:
        g = groups[number]
        # 玩法在 playing_data 中按 单选->组三->组六 排序, 与原版云端一致。
        plays_sorted = sorted(g["plays"].items(), key=lambda kv: _CATEGORY_ORDER.get(kv[1]["cat"], 9))
        playing_data = "".join(f"[{name}/{pg['zhu']}]" for name, pg in plays_sorted)
        # 逐张票计算赔付(与客户端统计详情弹窗一致):
        #   散票 = 中奖注数×单注奖金, 单票超阈值打 8 折;
        #   合买 = 中奖注数×单注奖金×(combination_mun/combination_share) 按已卖股折股。
        compensation = 0
        for t in g["tickets"].values():
            fen = t["fen"]
            if not t["sanpiao"] and t["share"]:
                fen = round(fen * t["mun"] / t["share"])
            if t["sanpiao"] and fen > SANPIAO_DISCOUNT_THRESHOLD_FEN:
                fen = int(fen * SANPIAO_DISCOUNT_RATE)
            compensation += fen
        data.append({
            "number": number,
            "number_id": ",".join(g["ids"]),
            "serial_number": ",".join(g["serials"]),
            "compensation_price": str(compensation),
            "playing_data": playing_data,
        })

    # 旧版 ASA.exe 统计3D 按服务端返回顺序原样渲染; 此处按赔付金额(分)降序,
    # 同赔付时按号码字典序升序, 避免刷新时次序跳动。
    data.sort(key=lambda row: (-int(row["compensation_price"] or 0), row["number"]))

    log.info("tongji mc=%s code=%s zh=%s ct=%s -> %d rows / %d groups",
             Machine_code, code, zhanghao_id, combination_type, len(rows), len(data))

    # 将当期销量(总金额分) + 3D 统计快照写入 PeriodStats (upsert)
    if Machine_code and code:
        try:
            sale_amount_fen = db.scalar(
                select(func.sum(cast(PrintHistory.price, Integer)))
                .where(PrintHistory.machine_code == Machine_code)
                .where(PrintHistory.code == code)
                .where(PrintHistory.delete_type != "1")
            ) or 0
            snapshot = [{"number": d["number"], "compensation_price": d["compensation_price"]} for d in data]
            existing = db.execute(
                select(PeriodStats)
                .where(PeriodStats.machine_code == Machine_code)
                .where(PeriodStats.code == code)
            ).scalar_one_or_none()
            now = app_now()
            if existing:
                existing.sale_amount_fen = sale_amount_fen
                existing.tongji_snapshot = snapshot
                existing.tongji_at = now
                existing.updated_at = now
                if existing.winning_number:
                    existing.total_compensation_fen = _lookup_compensation(snapshot, existing.winning_number)
            else:
                db.add(PeriodStats(
                    machine_code=Machine_code,
                    code=code,
                    sale_amount_fen=sale_amount_fen,
                    tongji_snapshot=snapshot,
                    tongji_at=now,
                    updated_at=now,
                ))
            db.commit()
        except Exception as exc:
            log.warning("tongji upsert PeriodStats failed: %s", exc)
            db.rollback()

    return JSONResponse({"status": "1", "msg": "获取成功", "data": data})


# ---------------------------------------------------------------------------
# 「统计3D」折叠行点开 -> 详情窗口 piliangchaid.php(批量按 ID 查记录)
# ---------------------------------------------------------------------------

@router.post("/piliangchaid.php")
async def piliangchaid(request: Request, db: Session = Depends(get_db)):
    """
    某条折叠记录被点开时的明细查询, 两种入参(客户端按场景二选一):

      统计3D 详情: id_list=["700001",...]            -> 按 server_id 批量查
      合买   详情: combination_id_list=["LB_xxxx",...] -> 按 combination_id 批量查

    返回完整记录(格式同历史列表), 供详情窗口逐票展示。
    """
    raw = await request.body()
    fields = dict(parse_qsl(raw.decode("utf-8", "replace"), keep_blank_values=True))
    ok, why = verify_request(fields)
    if not ok:
        return _err(why)

    machine_code = fields.get("Machine_code", "")
    id_list = _parse_playing_list(fields.get("id_list", ""))                       # 复用 JSON 数组解析
    cid_list = _parse_playing_list(fields.get("combination_id_list", ""))

    if cid_list:
        rows = db.execute(
            select(PrintHistory)
            .where(PrintHistory.machine_code == machine_code)
            .where(PrintHistory.combination_id.in_(cid_list))
            .where(PrintHistory.delete_type != "1")
        ).scalars().all()
        by_cid: dict[str, list[PrintHistory]] = {}
        for r in rows:
            by_cid.setdefault(r.combination_id, []).append(r)
        data = [build_history_row(r) for c in cid_list for r in by_cid.get(c, [])]
        log.info("piliangchaid mc=%s cids=%d -> %d rows", machine_code, len(cid_list), len(data))
        return JSONResponse({"status": "1", "msg": "获取成功", "data": data})

    if not id_list:
        return JSONResponse({"status": "1", "msg": "获取成功", "data": []})

    rows = db.execute(
        select(PrintHistory)
        .where(PrintHistory.machine_code == machine_code)
        .where(PrintHistory.server_id.in_(id_list))
        .where(PrintHistory.delete_type != "1")
    ).scalars().all()

    by_id = {r.server_id: r for r in rows}
    data = [build_history_row(by_id[i]) for i in id_list if i in by_id]

    log.info("piliangchaid mc=%s ids=%d -> %d rows", machine_code, len(id_list), len(data))
    return JSONResponse({"status": "1", "msg": "获取成功", "data": data})


# ---------------------------------------------------------------------------
# 「合买客户列表」hemaikehuliebiao.php
# 点开合买记录时拉取该合买的认购客户/份额明细。本系统不做线上认购,
# 与原版云端一致返回空 data(原版抓包: {"status":"1","msg":"获取成功","data":[]})。
# ---------------------------------------------------------------------------

@router.post("/hemaikehuliebiao.php")
async def hemaikehuliebiao(request: Request, db: Session = Depends(get_db)):
    raw = await request.body()
    fields = dict(parse_qsl(raw.decode("utf-8", "replace"), keep_blank_values=True))
    ok, why = verify_request(fields)
    if not ok:
        return JSONResponse({"status": "0", "msg": why, "data": []})

    log.info("hemaikehuliebiao mc=%s combination_id=%s -> 0 customers",
             fields.get("Machine_code", ""), fields.get("combination_id", ""))
    return JSONResponse({"status": "1", "msg": "获取成功", "data": []})


# ---------------------------------------------------------------------------
# 登录: 默认本地返回登录成功(脱离云端机器码鉴权)。
#   云端已对授权机器码返回"机器码不存在"导致客户端进不了首页, 故登录不再依赖云端。
#   login_passthrough=True 时仍可透传云端, 但仅在云端 status=1 才采用其响应,
#   否则自动回退本地登录; notes(账号名称)一律清空, 让历史列表"名称"列显示为空。
# ---------------------------------------------------------------------------

def _local_login_response(machine_code: str = "", db: Session | None = None) -> dict[str, Any]:
    settings = get_settings()
    mc = machine_code
    account_id = settings.account_zhanghao_id
    default_address = get_login_address(db) if db is not None else settings.login_address
    address = _saved_addresses.get(f"{mc}:{account_id}", default_address)
    notes = settings.account_notes if account_id == "0" else ""
    return {
        "status": "1",
        "msg": "登录成功",
        "data": {
            "Machine_code": mc,
            "zhanghao_id": account_id,
            "Printing": "1",
            "manage": "0",
            "notes": notes,
            "junior": [{"zhanghao_id": account_id, "notes": notes}],
            "tishi": "",
            "team": [],
            "address": address,
        },
    }


@router.post("/zhanghao_denglu.php")
async def zhanghao_denglu(request: Request, db: Session = Depends(get_db)):
    raw = await request.body()
    fields = dict(parse_qsl(raw.decode("utf-8", "replace"), keep_blank_values=True))
    machine_code = fields.get("Machine_code", "")
    settings = get_settings()
    record_client_machine(machine_code, endpoint="/ASA/zhanghao_denglu.php")

    if settings.require_machine_code and not is_machine_code_authorized(machine_code):
        msg = f"当前未授权：{machine_code}，请联系管理员后重新启动"
        record_client_machine(machine_code, endpoint="/ASA/zhanghao_denglu.php", reason=msg)
        log.warning("zhanghao_denglu auth fail: %s", msg)
        return JSONResponse({"status": "0", "msg": msg, "data": {}})

    ok, why = verify_request(fields)
    if not ok:
        log.warning("zhanghao_denglu auth fail: %s", why)
        return JSONResponse({"status": "0", "msg": why, "data": {}})

    if settings.login_passthrough:
        up = await _passthrough("zhanghao_denglu", raw, request)
        body = up.body if hasattr(up, "body") else None
        if body is not None and up.status_code == 200:
            try:
                obj = json.loads(body.decode("utf-8-sig"))  # 容错: 云端响应带 BOM
            except (UnicodeDecodeError, json.JSONDecodeError, ValueError):
                obj = None
            if isinstance(obj, dict) and str(obj.get("status")) == "1":
                data = obj.get("data")
                if isinstance(data, dict):
                    data["notes"] = ""
                    for key in ("junior", "team"):
                        arr = data.get(key)
                        if isinstance(arr, list):
                            for item in arr:
                                if isinstance(item, dict) and "notes" in item:
                                    item["notes"] = ""
                log.info("zhanghao_denglu 透传云端成功 (notes 已清空)")
                return JSONResponse(obj)
            log.warning("zhanghao_denglu 云端非成功响应, 回退本地登录: %s",
                        body.decode("utf-8", "replace")[:200])
        else:
            log.warning("zhanghao_denglu 云端透传失败, 回退本地登录")

    log.info("zhanghao_denglu 本地登录 mc=%s", machine_code)
    return JSONResponse(_local_login_response(machine_code, db))


# ---------------------------------------------------------------------------
# 以下接口原先走 fallback 透传云端, 现按客户端语义本地实装(彻底脱离云端)。
#   chaxunyonghu / baocundizhi               账号信息查询 / 地址保存
#   gaojichaxun / gaojitongji / yujingchaxun 高级查询 / 高级统计 / 预警查询
#   zuixin_paoshouzhushu                     跑手注数统计
#   hemaifuzhi / zuixin_hemaishanchurenyuan  合买复制 / 合买删除认购人员
# 抓包日志里这几个接口从未被调用过, 故无云端真实响应可逐字节比对; 这里按客户端
# 请求参数(业务接口面板默认值: page/code_kaishi/code_jieshu/red/compensation_price...)
# 与 print_history 数据模型实现等价逻辑, 响应沿用既有 {status,msg,data} 信封。
# ---------------------------------------------------------------------------

def _parse_form(raw: bytes) -> dict[str, str]:
    return dict(parse_qsl(raw.decode("utf-8", "replace"), keep_blank_values=True))

@router.post("/chaxunyonghu.php")
async def chaxunyonghu(request: Request, db: Session = Depends(get_db)):
    """查询用户信息。客户端登录后立即调用并解析 data.{zhanghao_id,notes,address,tishi}。"""
    fields = _parse_form(await request.body())
    ok, why = verify_request(fields)
    if not ok:
        return _err(why)
    zhanghao_id = fields.get("zhanghao_id", "") or get_settings().account_zhanghao_id
    mc = fields.get("Machine_code", "")
    address = _saved_addresses.get(f"{mc}:{zhanghao_id}", get_login_address(db))
    settings = get_settings()
    notes = settings.account_notes if zhanghao_id == settings.account_zhanghao_id else ""
    return JSONResponse({
        "status": "1",
        "msg": "获取成功",
        "data": {"zhanghao_id": zhanghao_id, "notes": notes, "address": address, "tishi": ""},
    })


@router.post("/baocundizhi.php")
async def baocundizhi(request: Request, db: Session = Depends(get_db)):
    """保存地址。客户端不解析返回内容, 落日志后回确认即可。"""
    fields = _parse_form(await request.body())
    ok, why = verify_request(fields)
    if not ok:
        return JSONResponse({"status": "0", "msg": why})
    mc = fields.get("Machine_code", "")
    zh = fields.get("zhanghao_id", "") or get_settings().account_zhanghao_id
    address = fix_aa_utf8(fields.get("address", ""))
    _saved_addresses[f"{mc}:{zh}"] = address
    if zh == get_settings().account_zhanghao_id:
        set_login_address(db, address)
    log.info("baocundizhi mc=%s zh=%s address=%s", mc, zh, address)
    return JSONResponse({"status": "1", "msg": "保存成功"})


@router.post("/gaojichaxun.php")
async def gaojichaxun(request: Request, db: Session = Depends(get_db)):
    """高级查询: 按期号区间/账号/类型筛选打印记录, 返回完整记录行(格式同历史列表)。"""
    fields = _parse_form(await request.body())
    ok, why = verify_request(fields)
    if not ok:
        return _err(why)
    rows = db.execute(
        select(PrintHistory).where(*history_filters_from_asa(fields))
        .order_by(PrintHistory.sale_time.desc())
    ).scalars().all()
    data = [build_history_row(r) for r in rows]
    log.info("gaojichaxun mc=%s code=[%s,%s] -> %d rows",
             fields.get("Machine_code", ""), fields.get("code_kaishi", ""),
             fields.get("code_jieshu", ""), len(data))
    return JSONResponse({"status": "1", "msg": "获取成功", "data": data})


@router.post("/gaojitongji.php")
async def gaojitongji(request: Request, db: Session = Depends(get_db)):
    """高级统计: 同高级查询的筛选条件, 返回汇总(总票数/总金额/总注数/总赔付)。"""
    fields = _parse_form(await request.body())
    ok, why = verify_request(fields)
    if not ok:
        return _err(why)
    rows = db.execute(select(PrintHistory).where(*history_filters_from_asa(fields))).scalars().all()
    total_price = sum(_to_int(r.price) for r in rows)
    total_zhu = sum(_to_int(r.calculate) for r in rows)
    total_payout = 0
    for r in rows:
        zhu = _to_int(r.price) // ZHU_PRICE_FEN
        total_payout += zhu * _prize_fen_3d(_short_play_3d(r.playing))
    data = {
        "total_count": str(len(rows)),
        "total_price": str(total_price),
        "total_zhu": str(total_zhu),
        "total_compensation": str(total_payout),
    }
    log.info("gaojitongji mc=%s -> count=%d price=%d zhu=%d payout=%d",
             fields.get("Machine_code", ""), len(rows), total_price, total_zhu, total_payout)
    return JSONResponse({"status": "1", "msg": "获取成功", "data": data})


@router.post("/yujingchaxun.php")
async def yujingchaxun(request: Request, db: Session = Depends(get_db)):
    """预警查询: 列出在某开奖号(或不限)下单票应赔超过阈值的记录。
    阈值取请求 compensation_price(分), 缺省 0 = 全部返回; 每行附 zuigaopei 字段。"""
    fields = _parse_form(await request.body())
    ok, why = verify_request(fields)
    if not ok:
        return _err(why)
    threshold = _to_int(fields.get("compensation_price", "0"))
    rows = db.execute(
        select(PrintHistory).where(*history_filters_from_asa(fields))
        .order_by(PrintHistory.sale_time.desc())
    ).scalars().all()
    data = []
    for r in rows:
        zhu = _to_int(r.price) // ZHU_PRICE_FEN
        payout = zhu * _prize_fen_3d(_short_play_3d(r.playing))
        if payout >= threshold:
            row = build_history_row(r)
            row["zuigaopei"] = str(payout)
            data.append(row)
    log.info("yujingchaxun mc=%s threshold=%d -> %d/%d rows",
             fields.get("Machine_code", ""), threshold, len(data), len(rows))
    return JSONResponse({"status": "1", "msg": "获取成功", "data": data})


@router.post("/zuixin_paoshouzhushu.php")
async def zuixin_paoshouzhushu(request: Request, db: Session = Depends(get_db)):
    """跑手注数统计: 按账号(zhanghao_id)聚合注数与金额。"""
    fields = _parse_form(await request.body())
    ok, why = verify_request(fields)
    if not ok:
        return _err(why)
    rows = db.execute(select(PrintHistory).where(*history_filters_from_asa(fields))).scalars().all()
    agg: dict[str, dict[str, int]] = {}
    for r in rows:
        a = agg.setdefault(r.zhanghao_id or "0", {"zhu": 0, "price": 0, "count": 0})
        a["zhu"] += _to_int(r.calculate)
        a["price"] += _to_int(r.price)
        a["count"] += 1
    data = [
        {"zhanghao_id": k, "zhushu": str(v["zhu"]),
         "price": str(v["price"]), "count": str(v["count"])}
        for k, v in agg.items()
    ]
    log.info("zuixin_paoshouzhushu mc=%s -> %d accounts", fields.get("Machine_code", ""), len(data))
    return JSONResponse({"status": "1", "msg": "获取成功", "data": data})


@router.post("/hemaifuzhi.php")
async def hemaifuzhi(request: Request, db: Session = Depends(get_db)):
    """合买复制: 把某 combination_id 整组彩票克隆为一个新的合买组(新 combination_id)。"""
    fields = _parse_form(await request.body())
    ok, why = verify_request(fields)
    if not ok:
        return JSONResponse({"status": "0", "msg": why})
    machine_code = fields.get("Machine_code", "")
    combination_id = fields.get("combination_id", "")
    if not combination_id:
        return JSONResponse({"status": "0", "msg": "缺少 combination_id"})

    src = db.execute(
        select(PrintHistory)
        .where(PrintHistory.machine_code == machine_code)
        .where(PrintHistory.combination_id == combination_id)
        .where(PrintHistory.delete_type != "1")
        .order_by(PrintHistory.sale_time)
    ).scalars().all()
    if not src:
        return JSONResponse({"status": "0", "msg": "合买记录不存在"})

    now = app_now()
    new_cid = _gen_combination_id(now, "1")
    new_ids: list[str] = []
    for r in src:
        clone = PrintHistory(
            server_id="",
            machine_code=r.machine_code,
            zhanghao_id=r.zhanghao_id,
            zhanghao_appid=r.zhanghao_appid,
            ticket_code=_gen_ticket_code(),
            string_code=_gen_string_code(),
            cash_price="",
            winning_numbers=r.winning_numbers,
            print_type=r.print_type,
            serial_number=_next_serial(db, machine_code, now),
            sale_time=now,
            create_time=now,
            update_time=now,
            playing=r.playing,
            price=r.price,
            code=r.code,
            combination_type="1",
            combination_id=new_cid,
            combination_share=r.combination_share,
            combination_price="",
            combination_mun="",
            activity=r.activity,
            notes=r.notes,
            calculate=r.calculate,
            numbers=list(r.numbers or []),
            delete_type="0",
            raw_json=r.raw_json,
        )
        db.add(clone)
        db.flush()
        clone.server_id = str(700000 + clone.id)
        new_ids.append(clone.server_id)
    db.commit()
    log.info("hemaifuzhi mc=%s src_cid=%s -> new_cid=%s ids=%s",
             machine_code, combination_id, new_cid, ",".join(new_ids) or "-")
    return JSONResponse({"status": "1", "msg": "复制成功", "combination_id": new_cid})


@router.post("/zuixin_hemaishanchurenyuan.php")
async def zuixin_hemaishanchurenyuan(request: Request):
    """删除合买认购人员: 本系统不做线上认购(hemaikehuliebiao 恒空), 故为幂等确认。"""
    fields = _parse_form(await request.body())
    ok, why = verify_request(fields)
    if not ok:
        return JSONResponse({"status": "0", "msg": why})
    log.info("zuixin_hemaishanchurenyuan mc=%s combination_id=%s id=%s -> noop ok",
             fields.get("Machine_code", ""), fields.get("combination_id", ""),
             fields.get("id", ""))
    return JSONResponse({"status": "1", "msg": "删除成功"})


# ---------------------------------------------------------------------------
# 兜底: 任意未实现的 /ASA/*.php
# ---------------------------------------------------------------------------

@router.post("/{php_name}.php")
async def asa_fallback(php_name: str, request: Request):
    """
    其它尚未实装的 /ASA/*.php (主要是合买相关:
      zuixin_hemaijiagou / hemaikehuliebiao / dayinhemai /
      zuixin_hemaishanchurenyuan / hemaishanchu / hemaifuzhi ...)。

    fallback_passthrough=True 时: 把请求原样转发原版云端并回传, 配合 asa-debug
      中间件即可一次性抓全合买流程各接口的真实请求+响应, 供逆向实装。
    否则: 回显请求体 + msg=stub。
    """
    settings = get_settings()
    raw = await request.body()

    if settings.fallback_passthrough:
        url = f"{settings.upstream_base_url.rstrip('/')}/ASA/{php_name}.php"
        headers = {
            "Content-Type": request.headers.get(
                "content-type", "application/x-www-form-urlencoded; Charset=UTF-8"
            ),
            "User-Agent": request.headers.get("user-agent", "Mozilla/4.0"),
        }
        try:
            async with httpx.AsyncClient(timeout=15) as client:
                up = await client.post(url, content=raw, headers=headers)
        except httpx.HTTPError as exc:
            log.warning("fallback passthrough -> %s FAILED: %s", url, exc)
            return _err(f"upstream forward failed: {exc}")
        log.info("fallback passthrough /ASA/%s.php -> status=%d bytes=%d",
                 php_name, up.status_code, len(up.content))
        return Response(
            content=up.content,
            status_code=up.status_code,
            media_type=up.headers.get("content-type", "application/json;charset=utf-8"),
        )

    received = dict(parse_qsl(raw.decode("utf-8", "replace"), keep_blank_values=True))
    log.warning("ASA stub hit /ASA/%s.php form=%s", php_name, received)
    return JSONResponse({
        "status": "1",
        "msg": "stub: not implemented",
        "php": php_name,
        "received": received,
        "data": [],
    })
