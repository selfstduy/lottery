"""
ORM models.

字段名/类型/默认值 已经按抓包到的服务器真实 JSON 完整对齐:
    POST /ASA/huoqulishiliebiao.php  ->
    {"status":"1","msg":"获取成功","price":<int>,"Sale_time":"...",
     "combination_price":[],"combination_zuigaopei":[],
     "data":[{<35+ 字段, 大多 string>, number1..number31:string}, ...]}

注意:
- 服务器返回所有"数字"字段都是 string (例如 "price":"1000")，外层 price 才是 int。
- ID / serial_number 也是 string，但保留可读语义就是数字串。
- number1..number31 在数据库里折叠成 JSON 数组 numbers; 接口层再展开。
- combination_id 形如 'DB_xxxx'(散票, 唯一/幂等键) / 'LB_xxxx'(合买, 同一次打印的多张彩票共用)。
"""

from datetime import datetime
from typing import List, Optional

from sqlalchemy import JSON, BigInteger, DateTime, Index, Integer, String, Text, UniqueConstraint
from sqlalchemy.orm import Mapped, mapped_column

from .database import Base


class PrintHistory(Base):
    __tablename__ = "print_history"

    id: Mapped[int] = mapped_column(BigInteger, primary_key=True, autoincrement=True)

    # 服务器返回的 "ID":"743430"; 不是 PK, 但唯一索引方便回查
    server_id: Mapped[str] = mapped_column(String(32), default="", index=True, comment="服务器内部主键 ID")

    machine_code: Mapped[str] = mapped_column(String(64), comment="设备机器码")
    zhanghao_id: Mapped[str] = mapped_column(String(32), default="0", comment="账号 id")
    zhanghao_appid: Mapped[str] = mapped_column(String(64), default="", comment="账号 appid")

    ticket_code: Mapped[str] = mapped_column(String(64), default="", comment="票码 4 段 hex")
    string_code: Mapped[str] = mapped_column(String(64), default="", comment="字符校验码 7 段")
    cash_price: Mapped[str] = mapped_column(String(32), default="", comment="兑奖金额")
    winning_numbers: Mapped[str] = mapped_column(String(255), default="", comment="开奖号码原文")
    print_type: Mapped[str] = mapped_column(String(8), default="3", comment="打印类型")
    serial_number: Mapped[str] = mapped_column(String(16), comment="主页 '流水号' 列")

    sale_time: Mapped[datetime] = mapped_column(DateTime, comment="主页 '时间' 列")
    create_time: Mapped[datetime] = mapped_column(DateTime, comment="服务端创建时间")
    update_time: Mapped[datetime] = mapped_column(DateTime, comment="服务端更新时间")

    playing: Mapped[str] = mapped_column(String(64), comment="主页 '玩法' 列, 如 3D单选/3D组选/合买...")
    price: Mapped[str] = mapped_column(String(32), default="0", comment="主页 '金额' 列, 服务端是字符串")
    code: Mapped[str] = mapped_column(String(16), comment="销售期 / 期号")

    combination_type: Mapped[str] = mapped_column(String(8), default="0", comment="组合类型(0/1/...)")
    # 合买: 一次打印里多张彩票共用同一个 combination_id(每张彩票各落一行), 故不能唯一。
    # 散票: 每行各自一个唯一 DB_ id。客户端用 combination_id 作为「合买」的分组键:
    #   打印历史按 combination_id 折叠成一行, 合买详情按 combination_id 展开成多行。
    combination_id: Mapped[str] = mapped_column(String(64), index=True, comment="组合id DB_/LB_xxxx(合买可多行共用)")
    combination_share: Mapped[str] = mapped_column(String(32), default="1000", comment="主页 '已卖' 列")
    combination_price: Mapped[str] = mapped_column(String(32), default="", comment="组合价格(仅某些记录有)")
    combination_mun: Mapped[str] = mapped_column(String(32), default="", comment="组合份数(仅某些记录有)")

    activity: Mapped[str] = mapped_column(String(64), default="", comment="活动")
    notes: Mapped[str] = mapped_column(String(255), default="", comment="备注")
    calculate: Mapped[str] = mapped_column(String(8), default="1", comment="是否参与计算")

    # 服务端 number1..number31 全部展开是 31 个字段, 这里折叠成 JSON 数组,
    # 接口层 build_history_row() 再把它解回 number1..number31:string
    numbers: Mapped[List[str]] = mapped_column(JSON, default=list, comment="号码数组(长度<=31)")

    delete_type: Mapped[str] = mapped_column(String(8), default="0", comment="删除类型")

    raw_json: Mapped[Optional[dict]] = mapped_column(JSON, default=None, comment="完整原始 json 行备份")

    created_at: Mapped[datetime] = mapped_column(
        DateTime, default=datetime.utcnow, nullable=False
    )

    __table_args__ = (
        Index("idx_mc_code_saletime", "machine_code", "code", "sale_time"),
        Index("idx_mc_zhanghao", "machine_code", "zhanghao_id"),
    )


class ClientMachine(Base):
    __tablename__ = "client_machines"

    id: Mapped[int] = mapped_column(BigInteger, primary_key=True, autoincrement=True)
    machine_code: Mapped[str] = mapped_column(String(64), unique=True, index=True, comment="客户端真实机器码")
    status: Mapped[str] = mapped_column(String(16), default="pending", index=True, comment="pending/approved")
    first_seen_at: Mapped[datetime] = mapped_column(DateTime, default=datetime.now, nullable=False)
    last_seen_at: Mapped[datetime] = mapped_column(DateTime, default=datetime.now, nullable=False)
    approved_at: Mapped[Optional[datetime]] = mapped_column(DateTime, default=None)
    last_endpoint: Mapped[str] = mapped_column(String(128), default="")
    last_reason: Mapped[str] = mapped_column(Text, default="")
    note: Mapped[str] = mapped_column(String(255), default="")


class SystemSetting(Base):
    __tablename__ = "system_settings"

    id: Mapped[int] = mapped_column(BigInteger, primary_key=True, autoincrement=True)
    key: Mapped[str] = mapped_column(String(64), unique=True, index=True)
    value: Mapped[str] = mapped_column(Text, default="")
    created_at: Mapped[datetime] = mapped_column(DateTime, default=datetime.now, nullable=False)
    updated_at: Mapped[datetime] = mapped_column(DateTime, default=datetime.now, onupdate=datetime.now)


class PeriodStats(Base):
    """每期统计快照: 由 tongji.php 自动写入, 管理后台可设置开奖号后回填赔付。"""
    __tablename__ = "period_stats"

    id: Mapped[int] = mapped_column(BigInteger, primary_key=True, autoincrement=True)
    machine_code: Mapped[str] = mapped_column(String(64), index=True, comment="客户端机器码")
    code: Mapped[str] = mapped_column(String(16), index=True, comment="期号")
    sale_amount_fen: Mapped[int] = mapped_column(Integer, default=0, comment="该期销售总金额(分), 同 huoqulishiliebiao 外层 price 字段")
    tongji_snapshot: Mapped[Optional[list]] = mapped_column(
        JSON, default=None,
        comment="tongji.php 返回的 data 快照(开奖号->赔付明细)"
    )
    winning_number: Mapped[str] = mapped_column(String(32), default="", comment="当期开奖号 d,d,d 格式")
    total_compensation_fen: Mapped[int] = mapped_column(Integer, default=0, comment="中奖总赔付额(分)")
    tongji_at: Mapped[Optional[datetime]] = mapped_column(DateTime, default=None, comment="最近一次 tongji.php 调用时间")
    updated_at: Mapped[datetime] = mapped_column(DateTime, default=datetime.now, onupdate=datetime.now)

    __table_args__ = (
        UniqueConstraint("machine_code", "code", name="uq_period_stats_mc_code"),
    )


class PeriodDrawResult(Base):
    """福彩 3D 官方开奖号, 按期号唯一存储, 供管理后台统计报表展示。"""
    __tablename__ = "period_draw_results"

    id: Mapped[int] = mapped_column(BigInteger, primary_key=True, autoincrement=True)
    code: Mapped[str] = mapped_column(String(16), unique=True, index=True, comment="期号")
    winning_number: Mapped[str] = mapped_column(String(32), comment="开奖号 d,d,d 格式")
    draw_date: Mapped[str] = mapped_column(String(32), default="", comment="官网开奖日期原文")
    fetched_at: Mapped[datetime] = mapped_column(DateTime, default=datetime.now, comment="最近一次拉取时间")
