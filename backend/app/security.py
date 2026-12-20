"""
secret = MD5(Machine_code + banben + timestamp + global_type + SECRET_KEY)
"""

import hashlib
from typing import Mapping

from .config import get_settings
from .datetime_utils import app_now


def default_machine_note(machine_code: str) -> str:
    suffix = (machine_code or "").strip()[-6:] or "UNKNOWN"
    return f"客户端-{suffix}"


def compute_secret(
    machine_code: str,
    banben: str,
    timestamp: str,
    global_type: str,
    secret_key: str | None = None,
) -> str:
    key = secret_key if secret_key is not None else get_settings().secret_key
    payload = f"{machine_code}{banben}{timestamp}{global_type}{key}"
    return hashlib.md5(payload.encode("utf-8")).hexdigest()


def record_client_machine(machine_code: str, endpoint: str = "", reason: str = "") -> None:
    if not machine_code:
        return

    from .database import SessionLocal
    from .models import ClientMachine

    now = app_now()
    with SessionLocal() as db:
        row = db.query(ClientMachine).filter(ClientMachine.machine_code == machine_code).first()
        if row:
            row.last_seen_at = now
            row.last_endpoint = endpoint[:128]
            row.last_reason = reason[:1000]
            if not row.note:
                row.note = default_machine_note(machine_code)
        else:
            row = ClientMachine(
                machine_code=machine_code,
                status="pending",
                first_seen_at=now,
                last_seen_at=now,
                last_endpoint=endpoint[:128],
                last_reason=reason[:1000],
                note=default_machine_note(machine_code),
            )
            db.add(row)
        db.commit()


def is_machine_code_authorized(machine_code: str) -> bool:
    from .database import SessionLocal
    from .models import ClientMachine

    with SessionLocal() as db:
        row = db.query(ClientMachine).filter(ClientMachine.machine_code == machine_code).first()
        return bool(row and row.status == "approved")


def verify_request(form: Mapping[str, str]) -> tuple[bool, str]:
    """
    校验客户端 POST 体里的 Machine_code + secret 是否合法。
    返回 (是否合法, 失败原因)。
    """
    settings = get_settings()

    if settings.require_machine_code:
        mc = form.get("Machine_code", "")
        if not is_machine_code_authorized(mc):
            reason = f"Machine_code not licensed: {mc!r}"
            record_client_machine(mc, reason=reason)
            return False, reason

    if settings.require_secret:
        mc = form.get("Machine_code", "")
        bb = form.get("banben", "")
        ts = form.get("timestamp", "")
        gt = form.get("global_type", "")
        sent = form.get("secret", "")
        expected = compute_secret(mc, bb, ts, gt)
        if sent.lower() != expected.lower():
            reason = "secret mismatch"
            record_client_machine(mc, reason=reason)
            return False, reason

    return True, ""
