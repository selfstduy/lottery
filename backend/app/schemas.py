"""
Pydantic schemas. 仅 admin 接口使用; /ASA/*.php 路由返回原生 dict 直接构造,
不走 Pydantic, 因为服务器原格式带不少冗余 (number1..number31), 不适合用 model dump。
"""

from datetime import datetime
from typing import Any, List, Optional

from pydantic import BaseModel, Field


class PrintHistoryIn(BaseModel):
    machine_code: str
    server_id: str
    zhanghao_id: str = "0"
    zhanghao_appid: str = ""

    ticket_code: str = ""
    string_code: str = ""
    cash_price: str = ""
    winning_numbers: str = ""
    print_type: str = "3"
    serial_number: str

    sale_time: datetime
    create_time: datetime
    update_time: datetime

    playing: str
    price: str = "0"
    code: str

    combination_type: str = "0"
    combination_id: str
    combination_share: str = "1000"
    combination_price: str = ""
    combination_mun: str = ""

    activity: str = ""
    notes: str = ""
    calculate: str = "1"

    numbers: List[str] = Field(default_factory=list)
    delete_type: str = "0"
    raw_json: Optional[dict[str, Any]] = None


class PrintHistoryOut(PrintHistoryIn):
    id: int
    created_at: datetime

    class Config:
        from_attributes = True


class LoginIn(BaseModel):
    password: str


class ClientMachineNoteIn(BaseModel):
    note: str = ""


class SystemLoginAddressIn(BaseModel):
    login_address: str = Field(default="", max_length=255)


class PeriodWinningIn(BaseModel):
    """已废弃，保留仅为兼容旧版 admin 模块 import。"""
    code: str
    winning_number: str
    machine_code: str = ""


class AdminUserInfo(BaseModel):
    nickname: str


class LoginOut(BaseModel):
    token: str
    userInfo: AdminUserInfo


class StatsOverview(BaseModel):
    totalRecords: int
    totalPrice: int
    todayNew: int
    totalCodes: int


class StatsByCodeItem(BaseModel):
    code: str
    count: int
    price: int
    zhu: int


class StatsReport(BaseModel):
    total_count: int
    total_price: int
    total_zhu: int
    by_code: List[StatsByCodeItem]


class PageResult(BaseModel):
    records: List[PrintHistoryOut]
    total: int


class SystemInfo(BaseModel):
    account_zhanghao_id: str
    account_notes: str
    login_address: str
    require_machine_code: bool
    require_secret: bool
    upstream_base_url: str
    tongji_passthrough: bool
    huoqu_passthrough: bool
    login_passthrough: bool
    fallback_passthrough: bool
    service_version: str
