from datetime import datetime, timedelta, timezone

import jwt
from fastapi import Depends, HTTPException
from fastapi.security import HTTPAuthorizationCredentials, HTTPBearer

from .config import get_settings

_bearer = HTTPBearer(auto_error=False)


def create_token() -> str:
    settings = get_settings()
    payload = {
        "sub": "admin",
        "exp": datetime.now(timezone.utc)
        + timedelta(hours=settings.admin_jwt_expire_hours),
    }
    return jwt.encode(payload, settings.admin_jwt_secret, algorithm="HS256")


def verify_token(token: str) -> dict:
    settings = get_settings()
    try:
        return jwt.decode(token, settings.admin_jwt_secret, algorithms=["HS256"])
    except jwt.PyJWTError as exc:
        raise HTTPException(status_code=401, detail="登录已过期，请重新登录") from exc


def get_current_admin(
    credentials: HTTPAuthorizationCredentials | None = Depends(_bearer),
) -> dict:
    if not credentials or credentials.scheme.lower() != "bearer":
        raise HTTPException(status_code=401, detail="未登录")
    return verify_token(credentials.credentials)
