"""
一次性修脏数据。

在 zuixin_dayin 路由加 fix_aa_utf8 之前, starlette 把 AA 发的 UTF-8 字节按 latin-1
解码后存进了 DB。这些"假字符串"在新代码下用 GBK 输出时会变成大量 ?。

跑一次这个脚本, 把现有 print_history 表里所有可能含中文的字段重新 utf-8 还原。
幂等: 跑过一次再跑也不会再变 (fix_aa_utf8 只在含 0x80-0xFF 字符时才动手)。

用法:
    cd backend && python -m scripts.fix_legacy_charset
"""

from __future__ import annotations

from sqlalchemy import select

from app.database import SessionLocal
from app.models import PrintHistory
from app.responses import fix_aa_utf8

TEXT_FIELDS = ("playing", "winning_numbers", "activity", "notes")


def main() -> None:
    db = SessionLocal()
    try:
        rows = db.execute(select(PrintHistory)).scalars().all()
        changed = 0
        for r in rows:
            updated = False
            for f in TEXT_FIELDS:
                old = getattr(r, f) or ""
                new = fix_aa_utf8(old)
                if new != old:
                    setattr(r, f, new)
                    updated = True
            if isinstance(r.raw_json, dict):
                fixed_raw = {k: fix_aa_utf8(str(v)) for k, v in r.raw_json.items()}
                if fixed_raw != r.raw_json:
                    r.raw_json = fixed_raw
                    updated = True
            if updated:
                changed += 1
                print(f"[fix] id={r.id} server_id={r.server_id} playing={r.playing!r}")
        db.commit()
        print(f"done. scanned={len(rows)} changed={changed}")
    finally:
        db.close()


if __name__ == "__main__":
    main()
