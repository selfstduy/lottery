from functools import lru_cache
from pathlib import Path

from pydantic import Field
from pydantic_settings import BaseSettings, SettingsConfigDict


class Settings(BaseSettings):
    model_config = SettingsConfigDict(
        env_file=str(Path(__file__).resolve().parent.parent / ".env"),
        env_file_encoding="utf-8",
        case_sensitive=False,
        extra="ignore",
    )

    app_host: str = "0.0.0.0"
    app_port: int = 8000

    db_host: str = "127.0.0.1"
    db_port: int = 3306
    db_user: str = "printer"
    db_password: str = Field(min_length=1)
    db_name: str = "printer"
    echo_sql: bool = False

    secret_key: str = Field(min_length=32)
    require_machine_code: bool = True
    require_secret: bool = True

    # 原版云端地址 + tongji.php 透传开关。
    # 默认 False = 用本地实装的统计逻辑, 彻底脱离云端;
    # 仅当需要再次抓原版响应核对时临时置 True。
    upstream_base_url: str = "http://127.0.0.1:8001"
    tongji_passthrough: bool = False


    fallback_passthrough: bool = False

    huoqu_passthrough: bool = False

    # 登录透传开关: 默认 False = 本地直接返回登录成功, 彻底脱离云端机器码鉴权。
    # 云端已对授权机器码返回"机器码不存在", 透传只会失败; 置 True 时也仅在云端
    # 返回 status=1 才采用其响应, 否则自动回退本地登录。
    login_passthrough: bool = False

    # 本地登录响应字段(脱离云端时使用), 与历史抓包成功登录结构对齐。
    login_address: str = ""

    # 记录归属账号 id: 本地登录后客户端以此 id 归属打印记录。
    account_zhanghao_id: str = "0"
    account_notes: str = "管理员"

    admin_password: str = Field(min_length=12)
    admin_jwt_secret: str = Field(min_length=32)
    admin_jwt_expire_hours: int = 24

    # 福彩 3D 开奖号每日自动拉取 (Asia/Shanghai 本地时间)
    lottery_fetch_hour: int = 23
    lottery_fetch_minute: int = 0
    lottery_fetch_timezone: str = "Asia/Shanghai"

    @property
    def database_url(self) -> str:
        return (
            f"mysql+pymysql://{self.db_user}:{self.db_password}"
            f"@{self.db_host}:{self.db_port}/{self.db_name}?charset=utf8mb4"
        )


@lru_cache
def get_settings() -> Settings:
    return Settings()
