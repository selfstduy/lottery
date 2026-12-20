from sqlalchemy import select
from sqlalchemy.orm import Session

from .config import get_settings
from .models import SystemSetting

LOGIN_ADDRESS_KEY = "login_address"


def get_system_setting(db: Session, key: str, default: str = "") -> str:
    row = db.execute(select(SystemSetting).where(SystemSetting.key == key)).scalar_one_or_none()
    if row is None:
        return default
    return row.value


def set_system_setting(db: Session, key: str, value: str) -> SystemSetting:
    row = db.execute(select(SystemSetting).where(SystemSetting.key == key)).scalar_one_or_none()
    if row is None:
        row = SystemSetting(key=key, value=value)
        db.add(row)
    else:
        row.value = value
    db.commit()
    db.refresh(row)
    return row


def get_login_address(db: Session) -> str:
    return get_system_setting(db, LOGIN_ADDRESS_KEY, get_settings().login_address)


def set_login_address(db: Session, address: str) -> SystemSetting:
    return set_system_setting(db, LOGIN_ADDRESS_KEY, address)
