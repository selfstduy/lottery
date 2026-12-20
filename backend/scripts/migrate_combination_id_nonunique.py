"""把 print_history.combination_id 从唯一索引改成普通索引。

背景: 合买改成「一次打印多张彩票共用一个 combination_id」后, 同一 combination_id 会有多行,
原来的 UNIQUE 索引会导致第二行插入时 1062 Duplicate entry -> 后端 500 -> 客户端报错。

用法(在 .env 指向的 MySQL 上执行, 幂等):
    cd backend
    python -m scripts.migrate_combination_id_nonunique
"""

from sqlalchemy import text

from app.database import engine

TABLE = "print_history"
COL = "combination_id"


def main() -> None:
    with engine.begin() as conn:
        # 找出 combination_id 上的唯一索引名(MySQL 里 unique=True 通常索引名=列名)
        rows = conn.execute(text(
            "SELECT INDEX_NAME, NON_UNIQUE FROM information_schema.STATISTICS "
            "WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = :t AND COLUMN_NAME = :c"
        ), {"t": TABLE, "c": COL}).all()

        unique_idx = [name for name, non_unique in rows if int(non_unique) == 0]
        has_plain = any(int(non_unique) == 1 for _name, non_unique in rows)

        if not unique_idx:
            print(f"[skip] {TABLE}.{COL} 没有唯一索引, 无需迁移。现有索引: {[r[0] for r in rows]}")
        for name in unique_idx:
            conn.execute(text(f"ALTER TABLE {TABLE} DROP INDEX `{name}`"))
            print(f"[drop] 已删除唯一索引 `{name}`")

        if not has_plain:
            conn.execute(text(f"CREATE INDEX `ix_{TABLE}_{COL}` ON {TABLE} (`{COL}`)"))
            print(f"[create] 已创建普通索引 ix_{TABLE}_{COL}")
        else:
            print(f"[skip] {TABLE}.{COL} 已有普通索引")

    print("[done] combination_id 迁移完成")


if __name__ == "__main__":
    main()
