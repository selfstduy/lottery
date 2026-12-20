"""
显式初始化数据库表 + 导出建表 SQL。

为什么不直接写一份 schema.sql?
  - 表结构以 app/models.py 的 ORM 类为唯一源, 避免两份 schema 漂移
  - 这里只是把 ORM -> SQL 的 dump 显式化, 方便 review / 给 DBA 看

用法:
  # 在当前 .env 配置的 MySQL 上创建表 (启动 main.py 也会自动创建, 这里是显式版)
  python -m scripts.init_db --create

  # 把 ORM 对应的 CREATE TABLE 写到 db/schema.sql
  python -m scripts.init_db --dump

  # 一次完成: 写文件 + 建表
  python -m scripts.init_db --dump --create
"""

from __future__ import annotations

import argparse
from pathlib import Path

from sqlalchemy.dialects import mysql
from sqlalchemy.schema import CreateIndex, CreateTable

# 引入这些 import 是为了让 ORM 类被 Base.metadata 注册
from app.database import Base, engine
from app import models  # noqa: F401

SCHEMA_PATH = Path(__file__).resolve().parent.parent / "db" / "schema.sql"


def dump_schema_sql() -> str:
    """把 Base.metadata 里所有表的 CREATE TABLE + CREATE INDEX 渲染成 MySQL 方言的 SQL。"""
    dialect = mysql.dialect()
    parts: list[str] = [
        "-- !!! AUTO-GENERATED from app/models.py via scripts/init_db.py --dump",
        "-- !!! 不要手改, 改 app/models.py 后重新生成。",
        "",
        "SET NAMES utf8mb4;",
        "",
    ]
    for tbl in Base.metadata.sorted_tables:
        ddl = str(CreateTable(tbl).compile(dialect=dialect)).rstrip()
        parts.append(ddl + " ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;")
        parts.append("")
        for idx in tbl.indexes:
            idx_ddl = str(CreateIndex(idx).compile(dialect=dialect)).rstrip()
            parts.append(idx_ddl + ";")
        parts.append("")
    return "\n".join(parts).rstrip() + "\n"


def main() -> None:
    p = argparse.ArgumentParser(description="init / dump db schema")
    p.add_argument("--create", action="store_true",
                   help="在当前 .env 配置的 MySQL 上 CREATE TABLE (幂等, 已存在不动)")
    p.add_argument("--dump", action="store_true",
                   help=f"把 schema 写到 {SCHEMA_PATH.relative_to(SCHEMA_PATH.parent.parent)}")
    p.add_argument("--print", action="store_true",
                   help="把 schema 打到 stdout")
    args = p.parse_args()

    if not (args.create or args.dump or args.print):
        p.print_help()
        return

    if args.dump or args.print:
        sql = dump_schema_sql()
        if args.dump:
            SCHEMA_PATH.parent.mkdir(parents=True, exist_ok=True)
            SCHEMA_PATH.write_text(sql, encoding="utf-8")
            print(f"[dump] wrote {SCHEMA_PATH}")
        if args.print:
            print(sql)

    if args.create:
        Base.metadata.create_all(bind=engine)
        print(f"[create] tables ensured on {engine.url}")


if __name__ == "__main__":
    main()
